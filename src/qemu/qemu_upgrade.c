/*
 * qemu_upgrade.c: Implementation qemu live upgrade
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library.  If not, see
 * <http://www.gnu.org/licenses/>.
 */

#include <config.h>

#include "qemu_conf.h"
#include "qemu_upgrade.h"
#include "qemu_monitor.h"
#include "qemu_command.h"
#include "qemu_process.h"
#include "qemu_cgroup.h"

#include "vircommand.h"
#include "vircgroup.h"
#include "virpidfile.h"
#include "viralloc.h"
#include "virtime.h"
#include "virstring.h"
#include "virlog.h"

#define VIR_FROM_THIS VIR_FROM_QEMU

VIR_LOG_INIT("qemu.qemu_upgrade");

#define QEMU_UPGRADE_WAIT_TIME (1000ull * 1)
#define QEMU_SWITCH_WAIT_ITERATIONS    4

static void
qemuUpgradeUpdateJobType(qemuDomainJobInfoPtr jobInfo)
{
    switch ((qemuMonitorUpgradeStatus) jobInfo->stats.upgrade.status) {
    case QEMU_MONITOR_UPGRADE_STATUS_FAILED:
        jobInfo->status = QEMU_DOMAIN_JOB_STATUS_FAILED;
        break;

    case QEMU_MONITOR_UPGRADE_STATUS_DEFERRED:
        jobInfo->status = QEMU_DOMAIN_JOB_STATUS_PAUSED;
        break;

    case QEMU_MONITOR_UPGRADE_STATUS_SUCCESS:
        jobInfo->status = QEMU_DOMAIN_JOB_STATUS_COMPLETED;
        break;

    case QEMU_MONITOR_UPGRADE_STATUS_INACTIVE:
    case QEMU_MONITOR_UPGRADE_STATUS_LAST:
        break;
    }
}

static int
qemuDomainUpgradeValideHotpluggableVcpus(virQEMUDriverPtr driver,
                                         virDomainObjPtr vm,
                                         qemuDomainAsyncJob asyncJob)
{
    /* check if vm has hotpluggable vcpus */
    if (qemuDomainHasHotpluggableStartupVcpus(vm->def)) {
        if (qemuDomainRefreshVcpuInfo(driver, vm, asyncJob, false) < 0)
            return -1;

        if (qemuProcessValidateHotpluggableVcpus(vm->def) < 0)
            return -1;

        if (qemuProcessSetupHotpluggableVcpus(driver, vm, asyncJob) < 0)
            return -1;
    }

    return 0;
}

static int
qemuDomainUpgradeJobCheckStatus(virQEMUDriverPtr driver G_GNUC_UNUSED,
                                virDomainObjPtr vm,
                                qemuDomainAsyncJob asyncJob G_GNUC_UNUSED)
{
    qemuDomainObjPrivatePtr priv = vm->privateData;
    qemuDomainJobInfoPtr jobInfo = priv->job.current;
    char *error = NULL;
    int ret = -1;

    qemuUpgradeUpdateJobType(jobInfo);

    if (jobInfo->status == QEMU_DOMAIN_JOB_STATUS_FAILED) {
        virReportError(VIR_ERR_OPERATION_FAILED, _("%s"),
                       _("upgrade job unexpectedly failed"));
        goto cleanup;
    }

    ret = 0;

 cleanup:
    VIR_FREE(error);
    return ret;
}

/*
 * Check if cpr cmd complete
 * cpr-fork may publish failed, deferred, success events,
 * cpr-load-memfd may publish failed, success events.
 * if deferred event was got, cpr-load-memfd need to be called.
 * return value:
 * -1, cmd complete with failed
 *  0, cmd executing is in process
 *  1, cmd complete with success or deferred
 **/
static int
qemuUpgradeCPRCmdComplete(virQEMUDriverPtr driver G_GNUC_UNUSED,
                          virDomainObjPtr vm,
                          qemuDomainAsyncJob asyncJob G_GNUC_UNUSED)
{
    qemuDomainObjPrivatePtr priv = vm->privateData;
    qemuDomainJobInfoPtr jobInfo = priv->job.current;

    if (qemuDomainUpgradeJobCheckStatus(driver, vm, asyncJob) < 0)
        return -1;

    if ((jobInfo->status == QEMU_DOMAIN_JOB_STATUS_COMPLETED) ||
        (jobInfo->status == QEMU_DOMAIN_JOB_STATUS_PAUSED))
        return 1;

    return 0;
}

static int
qemuUpgradeWaitForCompletion(virQEMUDriverPtr driver,
                             virDomainObjPtr vm,
                             qemuDomainAsyncJob asyncJob)
{
    qemuDomainObjPrivatePtr priv = vm->privateData;
    qemuDomainJobInfoPtr jobInfo = priv->job.current;
    unsigned long long now;
    unsigned long long then;
    int rv;

    jobInfo->status = QEMU_DOMAIN_JOB_STATUS_UPGRADING;

    while ((rv = qemuUpgradeCPRCmdComplete(driver, vm, asyncJob)) < 1) {
        int rc = -1;

        if (rv < 0)
            return rv;

        if (virTimeMillisNow(&now) < 0)
            return -1;

        then = now + QEMU_UPGRADE_WAIT_TIME;

        rc = virDomainObjWaitUntil(vm, then);

        if (rc == 1)
            continue;

        if (rc < 0) {
            if (virDomainObjIsActive(vm))
                jobInfo->status = QEMU_DOMAIN_JOB_STATUS_FAILED;
            return -1;
        }
    }

    return 0;
}

static int
qemuDomainUpdateMonitorPath(virDomainObjPtr vm)
{

    qemuDomainObjPrivatePtr priv = vm->privateData;
    virDomainChrSourceDefPtr current = priv->monConfig;
    virDomainChrSourceDefPtr child = vm->def->upgrade_conf->child_mon;

    if (virFileExists(child->data.nix.path)) {
        ignore_value(unlink(current->data.nix.path));
        if (symlink(child->data.nix.path, current->data.nix.path) < 0) {
            virReportSystemError(errno,
                                 _("Failed to create symlink '%s to '%s'"),
                                 current->data.nix.path, child->data.nix.path);
            return -1;
        }
    }

    return 0;
}

static int
qemuDomainUpgradeSwitchOver(virQEMUDriverPtr driver,
                            virDomainObjPtr vm,
                            qemuDomainAsyncJob asyncJob)
{
    qemuDomainObjPrivatePtr priv = vm->privateData;
    qemuMonitorPtr current_mon = NULL;
    qemuMonitorPtr child_mon = NULL;
    int tryount = 0;
    int ret = -1;

    /* backup current monitor */
    current_mon = priv->mon;
    child_mon = qemuDomainConnectChildMonitor(driver, vm);

    if ((!current_mon) || (!child_mon))
        return -1;

    priv->mon = child_mon;

    if (qemuProcessInitMonitor(driver, vm, asyncJob) < 0)
        goto rollback;

    if (qemuDomainUpgradeValideHotpluggableVcpus(driver, vm, asyncJob) < 0)
        goto rollback;

    if (qemuMigrationCapsCheck(driver, vm, asyncJob) < 0)
        goto rollback;

    if (qemuDomainObjEnterMonitorAsync(driver, vm, asyncJob) < 0)
        goto rollback;

    if (qemuMonitorCPRLoadMemfd(child_mon) < 0) {
        ignore_value(qemuDomainObjExitMonitor(driver, vm));
        goto rollback;
    }

    if (qemuDomainObjExitMonitor(driver, vm) < 0)
        goto rollback;

    if (qemuUpgradeWaitForCompletion(driver, vm, asyncJob) < 0)
        goto rollback;

    if (qemuDomainObjEnterMonitorAsync(driver, vm, asyncJob) < 0)
        goto rollback;

    if (qemuMonitorStartCPUs(child_mon) < 0) {
        ignore_value(qemuDomainObjExitMonitor(driver, vm));
        goto rollback;
    }

    if (qemuDomainObjExitMonitor(driver, vm) < 0)
        goto rollback;

    qemuMonitorSetQuitting(current_mon, true);

    priv->mon = current_mon;

    if (qemuDomainObjEnterMonitorAsync(driver, vm, asyncJob) < 0)
        goto rollback;

    if (qemuMonitorQuit(current_mon) < 0) {
        ignore_value(qemuDomainObjExitMonitor(driver, vm));
        goto rollback;
    }

    if (qemuDomainObjExitMonitor(driver, vm) < 0)
        goto rollback;

    while(qemuMonitorIsQuitting(priv->mon) &&
          tryount++ < QEMU_SWITCH_WAIT_ITERATIONS) {
        unsigned long long now;
        unsigned long long then;
        int rc = -1;

        if (virTimeMillisNow(&now) < 0)
            goto rollback;

        then = now + QEMU_UPGRADE_WAIT_TIME;
        rc = virDomainObjWaitUntil(vm, then);
        if (rc == 1) {
            /* QEMU_UPGRADE_WAIT_TIME time out */
            continue;
        }
    }

    if (qemuDomainUpdateMonitorPath(vm) < 0)
        goto rollback;

    priv->mon = child_mon;

    return 0;

rollback:
    priv->mon = current_mon;
    return ret;
}

static int
qemuDomainUpgradeJobStart(virQEMUDriverPtr driver,
                          virDomainObjPtr vm,
                          qemuDomainAsyncJob asyncJob,
                          virDomainJobOperation op,
                          unsigned long flags)
{
    virObjectEventPtr event = NULL;

    event = virDomainEventUpgradeNewFromObj(vm,
            VIR_DOMAIN_EVENT_UPGRADE_STATUS_BEGIN);
    virObjectEventStateQueue(driver->domainEventState, event);

    if (qemuDomainObjBeginAsyncJob(driver, vm, asyncJob,
                                   op, flags) < 0)
        return -1;

    qemuDomainObjSetAsyncJobMask(vm, QEMU_JOB_NONE);

    return 0;
}

static int
qemuDomainUpgradePostSetup(virQEMUDriverPtr driver,
                           virDomainObjPtr vm,
                           qemuDomainAsyncJob asyncJob)
{
    size_t i;

    VIR_INFO("Destroy disk secret info");
    for (i = 0; i < vm->def->ndisks; i++)
        qemuDomainSecretDiskDestroy(vm->def->disks[i]);

    /* TODO cleanup tap device */

    VIR_INFO("Refresh vCPU info");
    if (qemuDomainRefreshVcpuInfo(driver, vm, asyncJob, true) < 0)
        return -1;

    VIR_INFO("Verifying and updating provided guest CPU");
    if (qemuProcessUpdateAndVerifyCPU(driver, vm, asyncJob) < 0)
        return -1;

    VIR_INFO("Validate vCPU info");
    if (qemuDomainValidateVcpuInfo(vm) < 0)
        return -1;

    VIR_INFO("Persist vCPU order");
    qemuDomainVcpuPersistOrder(vm->def);

    VIR_INFO("Setting emulator tuning/settings");
    if (qemuProcessSetupEmulator(vm) < 0)
        return -1;

    VIR_INFO("Setting vCPU tuning/settings");
    if (qemuProcessSetupVcpus(vm) < 0)
        return -1;

    VIR_INFO("Detecting IOThread PIDs");
    if (qemuProcessDetectIOThreadPIDs(driver, vm, asyncJob) < 0)
        return -1;

    VIR_INFO("Setting global CPU cgroup (if required)");
    if (qemuSetupGlobalCpuCgroup(vm) < 0)
        return -1;

    VIR_INFO("Setting IOThread tuning/settings");
    if (qemuProcessSetupIOThreads(vm) < 0)
        return -1;

    VIR_INFO("Setting emulator scheduler");
    if (vm->def->cputune.emulatorsched &&
        virProcessSetScheduler(vm->pid,
                               vm->def->cputune.emulatorsched->policy,
                               vm->def->cputune.emulatorsched->priority) < 0)
        return -1;

    return 0;
}

int
qemuDomainDoUpgrade(virQEMUDriverPtr driver,
                    virDomainObjPtr vm,
                    unsigned int flags)
{
    g_autoptr(virCommand) cmd = NULL;
    qemuDomainObjPrivatePtr priv = vm->privateData;
    size_t nnicindexes = 0;
    g_autofree int *nicindexes = NULL;
    VIR_AUTOSTRINGLIST args = NULL;
    virObjectEventPtr event = NULL;
    g_autoptr(virQEMUDriverConfig) cfg = virQEMUDriverGetConfig(driver);
    size_t nargs = 0;
    int pid;
    int ret = -1;

    if (virDomainObjCheckActive(vm) < 0) {
        virReportError(VIR_ERR_OPERATION_UNSUPPORTED, "%s",
                       _("live update requires vm be running"));
        return -1;
    }

    if (vm->def->features[VIR_DOMAIN_FEATURE_UPGRADE] != VIR_TRISTATE_SWITCH_ON) {
        virReportError(VIR_ERR_OPERATION_UNSUPPORTED, "%s",
                       _("live update requires upgrade feature enabled"));
        return -1;
    }

    if (!virQEMUCapsGet(priv->qemuCaps, QEMU_CAPS_UPGRADE)) {
        virReportError(VIR_ERR_CONFIG_UNSUPPORTED, "%s",
                       _("upgrade feature is not available with this "
                         "QEMU binary"));
        return -1;
    }

    VIR_INFO("Beginning upgrade job");
    if (qemuDomainUpgradeJobStart(driver, vm, QEMU_ASYNC_JOB_UPGRADE,
                                  VIR_DOMAIN_JOB_OPERATION_UPGRADE, flags) < 0)
        goto endjob;

    VIR_INFO("Preparing child monitor path");
    if (qemuDomainUpgradePrepareMonitor(driver, vm,
                                        &vm->def->upgrade_conf->child_mon,
                                        priv->libDir) < 0)
        goto endjob;

    VIR_INFO("Setting up storage");
    if (qemuProcessPrepareDomainStorage(driver, vm, priv, cfg, flags) < 0)
        goto endjob;

    VIR_INFO("Building command line of child process for upgrade");
    if (!(cmd = qemuBuildCommandLine(driver, NULL,
                                     driver->securityManager,
                                     vm, NULL, NULL,
                                     VIR_NETDEV_VPORT_PROFILE_OP_CREATE,
                                     false, qemuCheckFips(vm),
                                     &nnicindexes, &nicindexes,
                                     QEMU_BUILD_COMMANDLINE_UPGRADE)))
        goto endjob;

    if (virCommandGetArgListRaw(cmd, &args, &nargs) < 0)
        goto endjob;

    /* check if vm active again */
    if (virDomainObjCheckActive(vm) < 0) {
        virReportError(VIR_ERR_OPERATION_UNSUPPORTED, "%s",
                       _("live update requires vm be running"));
        goto endjob;
    }

    VIR_INFO("Executing upgrading");
    if (qemuDomainObjEnterMonitorAsync(driver, vm,
                                       QEMU_ASYNC_JOB_UPGRADE) < 0)
        goto endjob;

    if (qemuMonitorCPRFork(qemuDomainGetMonitor(vm), args, nargs, &pid) < 0) {
        ignore_value(qemuDomainObjExitMonitor(driver, vm));
        goto endjob;
    }

    if (qemuDomainObjExitMonitor(driver, vm) < 0)
        goto endjob;

    if (pid < 0)
        goto endjob;

    VIR_INFO("Waiting for completion of upgrade");
    if (qemuUpgradeWaitForCompletion(driver, vm, QEMU_ASYNC_JOB_UPGRADE) < 0)
        goto endjob;

    VIR_INFO("Closing Qemu Guest Agent");
    if (priv->agent) {
        qemuAgentClose(priv->agent);
        priv->agent = NULL;
    }

    priv->beingSwitched = true;

    VIR_INFO("Doing switchover from current process");
    if (qemuDomainUpgradeSwitchOver(driver, vm, QEMU_ASYNC_JOB_UPGRADE) < 0)
        goto endjob;

    VIR_INFO("Updating pid");
    vm->pid = pid;
    if (virPidFileWritePath(priv->pidfile, pid) < 0)
        goto endjob;

    priv->beingSwitched = false;

    VIR_INFO("Connectting Qemu Guest Agent");
    if (qemuConnectAgent(driver, vm) < 0)
        goto endjob;

    VIR_INFO("Doing upgrade post setup");
    if (qemuDomainUpgradePostSetup(driver, vm, QEMU_ASYNC_JOB_UPGRADE) < 0)
        goto endjob;

    event = virDomainEventUpgradeNewFromObj(vm,
            VIR_DOMAIN_EVENT_UPGRADE_STATUS_SUCCESS);

    ret = 0;

endjob:
    if (ret < 0) {
        qemuDomainJobInfoPtr jobInfo = priv->job.current;

        if (jobInfo->status == QEMU_DOMAIN_JOB_STATUS_PAUSED) {
            if (qemuDomainObjEnterMonitorAsync(driver, vm,
                                               QEMU_ASYNC_JOB_UPGRADE) < 0)
                goto event;

            if (qemuMonitorStartCPUs(qemuDomainGetMonitor(vm)) < 0) {
                ignore_value(qemuDomainObjExitMonitor(driver, vm));
                goto event;
            }

            if (qemuDomainObjExitMonitor(driver, vm) < 0)
                goto event;
        }

event:
        event = virDomainEventUpgradeNewFromObj(vm,
                VIR_DOMAIN_EVENT_UPGRADE_STATUS_FAILED);
    }

    qemuDomainObjEndAsyncJob(driver, vm);
    virObjectEventStateQueue(driver->domainEventState, event);

    return ret;
}
