/*
 * snic_bf2.c: bf2 snic driver implementation
 *
 * Copyright (C) 2022 Chinatelecom, Inc.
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

#include "viralloc.h"
#include "virfile.h"
#include "snic.h"
#include "snic_bf2.h"
#include "snic_conf.h"
#include "snic_event.h"
#include "snic_agent.h"
#include "snic_recovery.h"
#include "virsnicdevobjlist.h"
#include "virstring.h"
#include "virlog.h"
#include "vircommand.h"
#include "conf/node_device_conf.h"
#include "virdomainobjlist.h"

#define VIR_FROM_THIS VIR_FROM_SNIC
#define BF2_DEV "/dev/mst/mt41686_pciconf0"
#define BF2_VID "15b3"
#define BF2_PID "a2d6"
#define VDPA_RPC_ADDR "127.0.0.1"
#define VDPA_RPC_PORT 12190

VIR_LOG_INIT("snic.snic_bf2");


struct SnicBF2State {
    virMutex lock;
    virQEMUDriverPtr qemu_driver;
    virSnicDevObjListPtr snic_devs;
} bf2State;

virSnicDevObjListPtr bf2_snic_devs;


static int
virSnicBF2Probe(struct snicDriver *drv)
{
    g_autoptr(virPCIDeviceList) list = NULL;

    (void)drv;

    if (virFileExists(BF2_DEV)) {
        return 0;
    }

    list = virPCIDeviceFindByVPID(BF2_VID, BF2_PID);
    if (!list || !virPCIDeviceListCount(list)) {
        return -1;
    }

    return 0;
}


static bool virSnicBF2CheckStatus(void)
{
    bool agent = SnicAgentIsStateOK();
    bool vdpa = SnicVdpaIsStateOK();

    if (!agent && !vdpa) {
        virReportError(VIR_ERR_INTERNAL_ERROR, "%s",
                       _("Can't perform action on abnormal snic-agent and vdpa"));
        return false;
    }

    if (!agent) {
        virReportError(VIR_ERR_INTERNAL_ERROR, "%s",
                       _("Can't perform action on abnormal snic-agent"));
        return false;
    }

    if (!vdpa) {
        virReportError(VIR_ERR_INTERNAL_ERROR, "%s",
                       _("Can't perform action on abnormal vdpa"));
        return false;
    }

    return true;
}


static int
virSnicBF2AssignNetDef(virDomainDefPtr def,
                       virDomainNetDefPtr net,
                       virSnicDevObjListPtr list)
{
    virSNICNetDefPtr snetDef = NULL;
    virSnicDevObjPtr sdevObj = NULL;

    snetDef = virSNICCreateSNICNetDef(net);
    sdevObj = virSnicDevObjListAssignNetDef(list, snetDef->port_uuid, snetDef);
    if (!sdevObj) {
        virSNICNetDefFree(snetDef);
        return -1;
    }
    virUUIDFormat(def->uuid, sdevObj->domain_uuid);
    virSnicDevObjEndAPI(&sdevObj);
    return 0;
}


static int
virSnicBF2AssignDiskDef(const virDomainDef *def,
                        virDomainDiskDefPtr disk,
                        virSnicDevObjListPtr list)
{
    virSNICDiskDefPtr sblkDef = NULL;
    virSnicDevObjPtr sdevObj = NULL;

    sblkDef = virSNICCreateSNICDiskDef(disk);
    sdevObj = virSnicDevObjListAssignDiskDef(list, sblkDef->attachmentid, sblkDef);
    if (!sdevObj) {
        virSNICDiskDefFree(sblkDef);
        return -1;
    }
    virUUIDFormat(def->uuid, sdevObj->domain_uuid);
    virSnicDevObjEndAPI(&sdevObj);
    return 0;
}


static int
virSnicBF2LoadSnicDevObj(virDomainObjPtr vm,
                         void *opaque)
{
    virSnicDevObjListPtr list = opaque;
    size_t i;
    virDomainNetDefPtr net = NULL;
    virDomainDiskDefPtr disk = NULL;
    virStorageSourceSNICDefPtr snic = NULL;
    char sdev_uuid[VIR_UUID_STRING_BUFLEN];

    virObjectLock(vm);
    if (!virDomainObjIsActive(vm)) {
        virObjectUnlock(vm);
        return 0;
    }

    for (i = 0; i < vm->def->nnets; i++) {
        net = vm->def->nets[i];
        if (net->type != VIR_DOMAIN_NET_TYPE_SNIC) {
            continue;
        }

        if (net->data.snic.vf_addr) {
            if (virSnicBF2AssignNetDef(vm->def, net, list) < 0) {
                virUUIDFormat(net->data.snic.uuid, sdev_uuid);
                VIR_WARN("Failed to assign snic net def %s to virsnicdevobjlist",
                          sdev_uuid);
            }
            virDomainNetSetSnicVFState(net, VIR_SNIC_VF_STATE_PROVISIONED);
        }
    }
    for (i = 0; i < vm->def->ndisks; i++) {
        disk = vm->def->disks[i];
        snic = disk->src->snic;
        if (disk->src->type != VIR_STORAGE_TYPE_SNIC) {
            continue;
        }

        if (snic->vf_addr) {
            if (virSnicBF2AssignDiskDef(vm->def, disk, list) < 0) {
                virUUIDFormat(snic->attachmentid, sdev_uuid);
                VIR_WARN("Failed to assign snic disk def %s to virsnicdevobjlist",
                          sdev_uuid);
            }
            virDomainDiskSetSnicVFState(disk, VIR_SNIC_VF_STATE_PROVISIONED);
        }
    }
    virObjectUnlock(vm);
    return 0;
}


static int
virSnicBF2Initialize(virQEMUDriverPtr qemu_driver)
{
    virSnicRPCServerInfoPtr rpcServer;

    bf2State.qemu_driver = qemu_driver;

    if (virMutexInit(&bf2State.lock) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR, "%s",
                       _("cannot initialize mutex"));
        return VIR_DRV_STATE_INIT_ERROR;
    }

    if (virSnicConfigLoadBF2() < 0) {
        return -1;
    }

    bf2State.snic_devs = virSnicDevObjListNew();
    if (!bf2State.snic_devs) {
        virSnicConfDispose();
        return -1;
    }
    virDomainObjListForEach(bf2State.qemu_driver->domains, false,
                            virSnicBF2LoadSnicDevObj,
                            bf2State.snic_devs);

    rpcServer = virSnicGetRPCServerInfo();
    SnicAgentInit(rpcServer->ip, (uint16_t)rpcServer->port,
                  rpcServer->interval, rpcServer->countToDeath,
                  qemu_driver->domainEventState);
    SnicAgentSetSnicDevList(bf2State.snic_devs);

    SnicVdpaInit(VDPA_RPC_ADDR, VDPA_RPC_PORT,
                 rpcServer->interval, rpcServer->countToDeath,
                 qemu_driver->domainEventState, bf2State.snic_devs);
    SnicEventSetEventState(qemu_driver->domainEventState);
    return 0;
}


static int
virSnicBF2Cleanup(void)
{
    virSnicConfDispose();
    SnicVdpaDeinit();
    SnicAgentDeinit();
    virSnicDevObjListFree(&bf2State.snic_devs);
    virMutexDestroy(&bf2State.lock);
    return 0;
}


typedef struct SnicBF2GetDescXMLParams {
    virSNICDevStats stats;
    virBufferPtr buf;
    size_t ndevs;
} SnicBF2GetDescXMLParams;

static int
SnicBF2GetDescXMLIterater(virSnicDevObjPtr snicdev,
                          void *opaque)
{
    SnicBF2GetDescXMLParams *param = opaque;
    virSNICDevStatsPtr stats = &param->stats;
    virBufferPtr buf = param->buf;
    virSNICNetDefPtr netdef = snicdev->u.def;
    virSNICDiskDefPtr diskdef = snicdev->u.diskdef;

    if (param->ndevs > 0 ||
        snicdev->dev_type != stats->dev_type) {
        return 0;
    }

    if (stats->dev_type == SNIC_DEVICE_TYPE_NET &&
        virPCIDeviceAddressEqual(&stats->vf_addr,
                                 &(snicdev->u.def->vf_addr))) {
        virBufferAdjustIndent(buf, 2);
        virBufferAsprintf(buf, "<domain>%s</domain>\n", snicdev->domain_uuid);
        virBufferAsprintf(buf, "<portid>%s</portid>\n", netdef->port_uuid);
        virBufferAsprintf(buf, "<portname>%s</portname>\n", netdef->port_name);
        virBufferAsprintf(buf, "<mac>%s</mac>\n", netdef->macaddr);
        virBufferAsprintf(buf, "<queue>%u</queue>\n", 2 * (netdef->queue_num ?: 1) + 2);
        virBufferAsprintf(buf, "<queuesz>%u</queuesz>\n", netdef->queue_size);
        virBufferAsprintf(buf, "<socket>%s</socket>\n", netdef->unix_path);
        virBufferAdjustIndent(buf, -2);
        param->ndevs++;
    } else if (stats->dev_type == SNIC_DEVICE_TYPE_BLK &&
        virPCIDeviceAddressEqual(&stats->vf_addr,
                                 &(snicdev->u.diskdef->vf_addr))) {
        virBufferAdjustIndent(buf, 2);
        virBufferAsprintf(buf, "<domain>%s</domain>\n", snicdev->domain_uuid);
        virBufferAsprintf(buf, "<attachid>%s</attachid>\n", diskdef->attachmentid);
        virBufferAsprintf(buf, "<pool>%s</pool>\n", diskdef->pool_name);
        virBufferAsprintf(buf, "<volume>%s</volume>\n", diskdef->rbd_name);
        virBufferAsprintf(buf, "<cluster>%s</cluster>\n", diskdef->cluster_uuid);
        virBufferAsprintf(buf, "<queue>%u</queue>\n", diskdef->queue_num ?: 1);
        virBufferAsprintf(buf, "<queuesz>%u</queuesz>\n", diskdef->queue_size);
        virBufferAsprintf(buf, "<socket>%s</socket>\n", diskdef->unix_path);
        virBufferAdjustIndent(buf, -2);
        param->ndevs++;
    }

    return 0;
}

static const char*
virSnicBF2GetState(void)
{
    bool agent = SnicAgentIsStateOK();
    bool vdpa = SnicVdpaIsStateOK();

    if (agent && vdpa)
        return "ready";
    if (!agent && !vdpa)
        return "syncing";
    if (!agent)
        return "asyncing";
    return "vsyncing";
}

static int
virSnicBF2FormatXML(virBufferPtr buf, virSnicDataPtr snic, unsigned int flags)
{
    size_t i = 0;
    size_t j = 0;
    size_t count = 0;
    size_t badcount;
    int vf = flags & VIR_NODE_GET_DPU_STATS_VF;

    if (!snic || !buf)
        return -1;

    virBufferAsprintf(buf, "<snic type='dpu'>\n");
    virBufferAdjustIndent(buf, 2);

    virBufferAsprintf(buf, "<model>%s</model>\n", snicDriverBF2.name);
    virBufferAsprintf(buf, "<state>%s</state>\n", virSnicBF2GetState());
    virBufferAsprintf(buf, "<numa>%u</numa>\n", snic->numa);
    virBufferAsprintf(buf, "<queue maxCount='%u' availCount='%u'/>\n",
                       snic->queue_max, snic->queue_avail);
    for (i = 0; snic->pfs && i < snic->num_pfs; i++) {
        virSnicPFDataPtr pfdata = (snic->pfs)[i];
        badcount = 0;
        count = 0;
        for (j = 0; j < pfdata->num_virtual_functions; j++) {
            if (pfdata->virtual_functions_status[j]) {
                badcount++;
            }
            if (!pfdata->virtual_functions_used[j] &&
                !pfdata->virtual_functions_status[j]) {
                count++;
            }
        }
        virBufferAsprintf(buf, "<physical_function domain='0x%04x' "
                          "bus='0x%02x' slot='0x%02x' function='0x%d' "
                          "type='%s' vfCount='%zu' vfAvail='%zu' vfBad='%zu'%s>\n",
                           pfdata->domain, pfdata->bus, pfdata->slot, pfdata->function,
                           pfdata->type == SNIC_DEVICE_TYPE_NET ? "virt-net" : "virt-blk",
                           pfdata->num_virtual_functions, count, badcount, vf ? "" : "/");
        if (!vf)
            continue;
        virBufferAdjustIndent(buf, 2);
        for (j = 0; j < pfdata->num_virtual_functions; j++) {
            SnicBF2GetDescXMLParams param = {0};
            const char *type = pfdata->type == SNIC_DEVICE_TYPE_NET ? "virt-net" : "virt-blk";
            const char *used = pfdata->virtual_functions_used[j] ? "yes" : "no";
            const int status = pfdata->virtual_functions_status[j];
            virPCIDeviceAddressPtr vfaddr = pfdata->virtual_functions[j];
            virBufferAsprintf(buf, "<virtualfunction domain='0x%04x' "
                              "bus='0x%02x' slot='0x%02x' function='0x%d' "
                              "type='%s' vfIndex='%zu' used='%s' status='0x%02x'%s>\n",
                               vfaddr->domain, vfaddr->bus, vfaddr->slot, vfaddr->function,
                               type, j, used, status, used[0] == 'y' ? "" : "/");
            if (used[0] == 'n')
                continue;

            virPCIDeviceAddressCopy(&param.stats.vf_addr, vfaddr);
            param.stats.dev_type = pfdata->type;
            param.buf = buf;
            virSnicDevObjListForEach(bf2State.snic_devs, SnicBF2GetDescXMLIterater, &param);
            if (param.ndevs == 0)
                VIR_INFO("No snicdevobj found for vf addr %04x:%02x:%02x.%d",
                          vfaddr->domain, vfaddr->bus, vfaddr->slot, vfaddr->function);
            virBufferAddLit(buf, "</virtualfunction>\n");
        }
        virBufferAdjustIndent(buf, -2);
        virBufferAddLit(buf, "</physical_function>\n");
    }

    virBufferAdjustIndent(buf, -2);
    virBufferAddLit(buf, "</snic>\n");

    return 0;
}

static virSnicPFDataPtr
virSnicBF2GetPFDeviceInfo(virConnectPtr nodeconn,
                            const char *device_name)
{
    virNodeDeviceDefPtr def = NULL;
    g_autofree char *xml = NULL;
    virNodeDevicePtr nodedev = NULL;
    virSnicPFDataPtr pfdata = NULL;
    virNodeDevCapPCIDevPtr pciDev = NULL;
    size_t i;

    if (!(nodedev = virNodeDeviceLookupByName(nodeconn, device_name)))
        goto cleanup;

    xml = virNodeDeviceGetXMLDesc(nodedev, 0);
    if (!xml)
        goto cleanup;

    def = virNodeDeviceDefParseString(xml, EXISTING_DEVICE, NULL);
    if (!def)
        goto cleanup;

    if (def->caps->data.type != VIR_NODE_DEV_CAP_PCI_DEV ||
        !(def->caps->data.pci_dev.flags | VIR_NODE_DEV_CAP_FLAG_PCI_VIRTUAL_FUNCTION))
        goto cleanup;

    pciDev = &(def->caps->data.pci_dev);

    pfdata = g_new0(virSnicPFData, 1);
    pfdata->id = 0;
    pfdata->domain = pciDev->domain;
    pfdata->bus = pciDev->bus;
    pfdata->slot = pciDev->slot;
    pfdata->function = pciDev->function;
    pfdata->num_virtual_functions = pciDev->num_virtual_functions;
    pfdata->virtual_functions = g_new0(virPCIDeviceAddressPtr,
                                       pfdata->num_virtual_functions);
    pfdata->virtual_functions_used = g_new0(bool, pfdata->num_virtual_functions);
    pfdata->virtual_functions_status = g_new0(int, pfdata->num_virtual_functions);
    for (i = 0; i < pfdata->num_virtual_functions; i++) {
        pfdata->virtual_functions[i] = g_new0(virPCIDeviceAddress, 1);
        virPCIDeviceAddressCopy(pfdata->virtual_functions[i],
                                pciDev->virtual_functions[i]);
    }

cleanup:
    virNodeDeviceDefFree(def);
    virObjectUnref(nodedev);

    return pfdata;

}


static int virSnicBF2GetPFDevicesInfoByType(virConnectPtr nodeconn,
                                            virSnicDataPtr snicData,
                                            virSnicDeviceTypePtr devconf,
                                            virSnicDeviceTyper type)
{
    size_t i;
    virSnicPFDataPtr pfdata = NULL;

    for (i = 0; i < devconf->pf_num; i++) {
        pfdata = virSnicBF2GetPFDeviceInfo(nodeconn,
                                           devconf->pf_device_names[i]);
        if (!pfdata) {
            VIR_WARN("Failed to get information of SNIC PF %s",
                     devconf->pf_device_names[i]);
            continue;
        }
        pfdata->type = type;
        snicData->pfs[snicData->num_pfs++] = pfdata;
    }
    return 0;
}


virSnicDataPtr virSnicBF2GetPFDevicesInfo(void)
{
    virSnicDataPtr snicData;
    virConnectPtr nodeconn;
    virSnicDeviceTypePtr netconf;
    virSnicDeviceTypePtr blkconf;

    if (!(nodeconn = virGetConnectNodeDev())) {
        return NULL;
    }

    snicData = g_new0(virSnicData, 1);
    netconf = virSnicGetDeviceType(SNIC_DEVICE_TYPE_NET);
    blkconf = virSnicGetDeviceType(SNIC_DEVICE_TYPE_BLK);
    snicData->pfs = g_new0(virSnicPFDataPtr, netconf->pf_num + blkconf->pf_num);
    snicData->num_pfs = 0;
    virSnicBF2GetPFDevicesInfoByType(nodeconn, snicData,
                                     netconf, SNIC_DEVICE_TYPE_NET);
    virSnicBF2GetPFDevicesInfoByType(nodeconn, snicData,
                                     blkconf, SNIC_DEVICE_TYPE_BLK);
    virObjectUnref(nodeconn);
    return snicData;
}


static void
virSnicBF2UpdatePFStats(virSnicPFDataPtr pfdata,
                        virSNICDevStatsListPtr statslist,
                        size_t *num_queues)
{
    size_t i;
    size_t j;

    if (!statslist) {
        return;
    }

    *num_queues = 0;
    for (i = 0; i < statslist->ndevs; i++) {
        if (pfdata->type != statslist->devs[i]->dev_type) {
            continue;
        }

        for (j = 0; j < pfdata->num_virtual_functions; j++) {
            if (virPCIDeviceAddressEqual(pfdata->virtual_functions[j],
                                         &statslist->devs[i]->vf_addr)) {
                pfdata->virtual_functions_used[j] = true;
                pfdata->virtual_functions_status[j] = statslist->devs[i]->status;
                (*num_queues) += statslist->devs[i]->queue_num;
            }
        }
    }
}

static virSnicDataPtr
virSnicBF2GetStats(void)
{
    virSnicDataPtr snicData = NULL;
    g_autoptr(virSNICDevStatsList) statslist = NULL;
    size_t i;
    size_t total_used_queues = 0;
    size_t num_queues;

    snicData = virSnicBF2GetPFDevicesInfo();
    if (!snicData) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       _("Failed to get snic pf device info"));
        return NULL;
    }

    statslist = virSnicDevObjListGetDevStats(bf2State.snic_devs);

    for (i = 0; i < snicData->num_pfs; i++) {
        num_queues = 0;
        virSnicBF2UpdatePFStats(snicData->pfs[i],
                                statslist,
                                &num_queues);
        total_used_queues += num_queues;
    }
    snicData->queue_max = virSnicGetTotalQueues();
    snicData->queue_avail = snicData->queue_max - total_used_queues;

    return snicData;
}


static int
virSnicBF2GetXMLDesc(virBufferPtr buf, unsigned int flags)
{

    virSnicDataPtr snicData = NULL;
    int ret = -1;

    snicData = virSnicBF2GetStats();
    if (!snicData) {
        return ret;
    }

    ret = virSnicBF2FormatXML(buf, snicData, flags);
    virSnicDataFree(snicData);
    return ret;
}


static bool virSnicBF2SnicVFExist(virPCIDeviceAddressPtr addr,
                                  virSnicDeviceTyper type)
{
    g_autoptr(virSnicData) snicData = NULL;
    virSnicPFDataPtr pfData = NULL;
    size_t i, j;

    snicData = virSnicBF2GetPFDevicesInfo();
    if (!snicData) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       _("Failed to get snic pf device info"));
        return false;
    }
    for (i = 0; i < snicData->num_pfs; i++) {
        pfData = snicData->pfs[i];
        if (pfData->type != type) {
            continue;
        }
        for (j = 0; j < pfData->num_virtual_functions; j++) {
            if (virPCIDeviceAddressEqual(addr, pfData->virtual_functions[j])) {
                return true;
            }
        }
    }
    return false;
}


static virPCIDeviceAddressPtr
virSnicBF2GetAvailVF(virSnicDeviceTyper type)
{
    g_autoptr(virSnicData) snicData = NULL;
    virSnicPFDataPtr pfData = NULL;
    size_t i, j;
    virPCIDeviceAddressPtr vf_addr = NULL;

    snicData = virSnicBF2GetStats();
    if (!snicData) {
        return NULL;
    }

    for (i = 0; i < snicData->num_pfs; i++) {
        pfData = snicData->pfs[i];
        if (pfData->type != type) {
            continue;
        }
        for (j = 0; j < pfData->num_virtual_functions; j++) {
            if (!pfData->virtual_functions_used[j] &&
                !pfData->virtual_functions_status[j]) {
                vf_addr = g_new0(virPCIDeviceAddress, 1);
                virPCIDeviceAddressCopy(vf_addr, pfData->virtual_functions[j]);
                return vf_addr;
            }
        }
    }
    return NULL;
}


static bool
virSnicBF2CheckVF(virPCIDeviceAddressPtr vf_addr,
                  virSnicDeviceTyper type)
{
    g_autoptr(virSNICDevStatsList) statslist = NULL;
    size_t i;
    g_autofree char *bdfstr = NULL;

    bdfstr = virPCIDeviceAddressAsString(vf_addr);
    if (!virSnicBF2SnicVFExist(vf_addr, type)) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       _("The supplied snic vf %s is not exist"), bdfstr);
        return false;
    }

    statslist = virSnicDevObjListGetDevStats(bf2State.snic_devs);
    for (i = 0; i < statslist->ndevs; i++) {
        if (statslist->devs[i]->dev_type != type) {
            continue;
        }
        if (virPCIDeviceAddressEqual(vf_addr,
                                     &statslist->devs[i]->vf_addr)) {
            virReportError(VIR_ERR_INTERNAL_ERROR,
                           _("The supplied snic vf %s is busy"), bdfstr);
            return false;
        }
    }
    return true;
}


static int
virSnicBF2AllocNetworkVF(virDomainDefPtr def, virDomainNetDefPtr net)
{
    int ret = -1;
    bool alloc = false;

    virMutexLock(&bf2State.lock);

    /* Try to allocate the specified vf */
    if (net->data.snic.vf_addr) {
        if (!virSnicBF2CheckVF(net->data.snic.vf_addr, SNIC_DEVICE_TYPE_NET)) {
            goto cleanup;
        }
    } else {
        net->data.snic.vf_addr = virSnicBF2GetAvailVF(SNIC_DEVICE_TYPE_NET);
        if (!net->data.snic.vf_addr) {
            goto cleanup;
        }
        alloc = true;
    }

    if (virSnicBF2AssignNetDef(def, net, bf2State.snic_devs) < 0) {
        if (alloc) {
            virPCIDeviceAddressFree(net->data.snic.vf_addr);
            net->data.snic.vf_addr = NULL;
        }
        goto cleanup;
    }

    ret = 0;
cleanup:
    virMutexUnlock(&bf2State.lock);
    return ret;
}


static int
virSnicBF2DeallocSnicDevObj(const unsigned char *uuid,
                            virSNICDevStatus status)
{
    virSnicDevObjPtr devObj = NULL;
    char uuidStr[VIR_UUID_STRING_BUFLEN];
    g_autofree char *newUuid = NULL;

    virUUIDFormat(uuid, uuidStr);
    devObj = virSnicDevObjListLookupByUUID(bf2State.snic_devs, uuidStr);
    if (devObj) {
        virSnicDevObjListRemove(bf2State.snic_devs, devObj);
        if (status) {
            /* We should keep a reference to the dangling vf on the snicdevobjlist,
             * and the uuid must be different from the orignal to make sure the same
             * disk/net confuration can be attached to different vf */
            virSnicDevSetDanglingStatus(devObj, status);

            newUuid = virSNICMakeDanglingUUID(uuidStr);
            virSnicDevObjListAdd(bf2State.snic_devs, newUuid, devObj);
        }
        virSnicDevObjEndAPI(&devObj);
    }
    return 0;
}


static int
virSnicBF2DeallocNetworkVF(virDomainDefPtr def G_GNUC_UNUSED,
                           virDomainNetDefPtr net,
                           virSNICDevStatus status)
{
    virSnicBF2DeallocSnicDevObj(net->data.snic.uuid, status);
    virPCIDeviceAddressFree(net->data.snic.vf_addr);
    net->data.snic.vf_addr = NULL;
    return 0;
}


static int
virSnicBF2AllocDiskVF(const virDomainDef *def, virDomainDiskDefPtr disk)
{
    virStorageSourceSNICDefPtr snic = disk->src->snic;
    int ret = -1;
    bool alloc = false;

    virMutexLock(&bf2State.lock);
    /* Try to allocate the specified vf */
    if (snic->vf_addr) {
        if (!virSnicBF2CheckVF(snic->vf_addr, SNIC_DEVICE_TYPE_BLK)) {
            goto cleanup;
        }
    } else {
        snic->vf_addr = virSnicBF2GetAvailVF(SNIC_DEVICE_TYPE_BLK);
        if (!snic->vf_addr) {
            virReportError(VIR_ERR_INTERNAL_ERROR,
                           _("No available snic blk vf found"));
            goto cleanup;
        }
        alloc = true;
    }

    if (virSnicBF2AssignDiskDef(def, disk, bf2State.snic_devs) < 0) {
        if (alloc) {
            virPCIDeviceAddressFree(snic->vf_addr);
            snic->vf_addr = NULL;
        }
        goto cleanup;
    }
    ret = 0;
cleanup:
    virMutexUnlock(&bf2State.lock);
    return ret;
}


static int
virSnicBF2DeallocDiskVF(const virDomainDef *def G_GNUC_UNUSED,
                        virDomainDiskDefPtr disk,
                        virSNICDevStatus status)
{
    virStorageSourceSNICDefPtr snic = disk->src->snic;

    virSnicBF2DeallocSnicDevObj(snic->attachmentid, status);
    virPCIDeviceAddressFree(snic->vf_addr);
    snic->vf_addr = NULL;
    return 0;
}


static int
virSnicBF2AddVdpaVf(const char *path, const char *bdf,
                    const char *dom, const char *clnt_id)
{
    if (SnicVdpaAddVF(path, bdf, dom, clnt_id) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       _("Failed to add vf %s socket %s to vdpa for %s id %s"),
                       bdf, path, dom ?: "", clnt_id ?: "");
        return -1;
    }

    return 0;
}


static int
virSnicBF2DelVdpaVf(const char *path, const char *bdf,
                    const char *dom, const char *clnt_id)
{
    if (SnicVdpaDelVF(path, bdf, dom, clnt_id) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       _("Failed to remove vf %s socket %s from vdpa for %s id %s"),
                       bdf, path, dom ?: "", clnt_id ?: "");
        return -1;
    }

    return 0;
}


static int
virSnicBF2AttachUserNetwork(virDomainDefPtr def,
                            virDomainNetDefPtr net)
{
    virSNICNetDefPtr snetDef = NULL;
    virSnicDevObjPtr sdevObj = NULL;

    snetDef = virSNICCreateSNICNetDef(net);
    sdevObj = virSnicDevObjListUpdateNetDef(bf2State.snic_devs, snetDef->port_uuid, snetDef);
    if (!sdevObj) {
        virSNICNetDefFree(snetDef);
        return -1;
    }
    virUUIDFormat(def->uuid, sdevObj->domain_uuid);
    virSnicDevObjEndAPI(&sdevObj);

    return SnicAgentAttachUserNetwork(snetDef);
}


static int
virSnicBF2DetachUserNetwork(virDomainDefPtr def G_GNUC_UNUSED,
                            virDomainNetDefPtr net)
{
    virSnicDevObjPtr sdevObj = NULL;
    char port_uuid[VIR_UUID_STRING_BUFLEN];
    int ret;

    virUUIDFormat(net->data.snic.uuid, port_uuid);
    sdevObj = virSnicDevObjListLookupByUUID(bf2State.snic_devs, port_uuid);
    if (!sdevObj) {
        VIR_WARN(_("No snicdevobj exist for disk %s"), port_uuid);
        return 0;
    }

    ret = SnicAgentDetachUserNetwork(sdevObj->u.def->port_uuid);
    virSnicDevObjEndAPI(&sdevObj);
    return ret;
}


static int
virSnicBF2AttachVolume(const virDomainDefPtr def,
                       virDomainDiskDefPtr disk)
{
    virSNICDiskDefPtr sdiskDef = NULL;
    virSnicDevObjPtr sdevObj = NULL;

    sdiskDef = virSNICCreateSNICDiskDef(disk);
    sdevObj = virSnicDevObjListUpdateDiskDef(bf2State.snic_devs, sdiskDef->attachmentid, sdiskDef);
    if (!sdevObj) {
        virSNICDiskDefFree(sdiskDef);
        return -1;
    }
    virUUIDFormat(def->uuid, sdevObj->domain_uuid);
    virSnicDevObjEndAPI(&sdevObj);

    return SnicAgentAttachVolume(sdiskDef);
}


static int
virSnicBF2DetachVolume(const virDomainDefPtr def G_GNUC_UNUSED,
                       virDomainDiskDefPtr disk)
{
    virStorageSourceSNICDefPtr snic = disk->src->snic;
    g_autofree char *bdfstr = NULL;
    char uuid[VIR_UUID_STRING_BUFLEN];

    virUUIDFormat(snic->attachmentid, uuid);
    bdfstr = virPCIDeviceAddressAsString(snic->vf_addr);
    return SnicAgentDetachVolume(bdfstr , uuid);
}


static int
virSnicBF2InterfaceAttach(virDomainDefPtr def, virDomainNetDefPtr net)
{
    int ret;
    g_autofree char *bdfstr = NULL;
    char port_uuid[VIR_UUID_STRING_BUFLEN];
    virSNICDevStatus status = 0;

    if (!virSnicBF2CheckStatus()) {
        return -1;
    }

    virUUIDFormat(net->data.snic.uuid, port_uuid);
    if (virDomainNetGetSnicVFState(net)) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       _("Snic interface '%s' is already attached"), port_uuid);
        return -1;
    }

    if (virSnicBF2AllocNetworkVF(def, net) < 0) {
        return -1;
    }
    virDomainNetSetSnicVFState(net, VIR_SNIC_VF_STATE_ALLOCATED);

    bdfstr = virPCIDeviceAddressAsString(net->data.snic.vf_addr);
    VIR_INFO(_("Attach SNIC VF %s for port_uuid %s"), bdfstr, port_uuid);
    if (virSnicBF2AttachUserNetwork(def, net) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                _("Failed to attach vf for port_uuid %s"), port_uuid);
        goto cleanup;
    }
    virDomainNetSetSnicVFState(net, VIR_SNIC_VF_STATE_PROVISIONED);

    ret = virSnicBF2AddVdpaVf(net->data.snic.vhu->data.nix.path, bdfstr,
                              def->name, "bf2_net");
    if (ret < 0) {
        goto cleanup;
    }
    virDomainNetSetSnicVFState(net, VIR_SNIC_VF_STATE_CONNECTED);
    return 0;

cleanup:
    if (virDomainNetGetSnicVFState(net) >= VIR_SNIC_VF_STATE_PROVISIONED) {
        if (virSnicBF2DetachUserNetwork(def, net) < 0) {
            status |= VIR_SNIC_DEV_STATUS_AGENT_DANGLING;
            VIR_WARN(_("Failed to detach vf %s for port_uui %s"), bdfstr, port_uuid);
        }
    }
    if (virDomainNetGetSnicVFState(net) >= VIR_SNIC_VF_STATE_ALLOCATED) {
        virSnicBF2DeallocNetworkVF(def, net, status);
    }
    virDomainNetSetSnicVFState(net, VIR_SNIC_VF_STATE_NONE);
    return -1;
}


static int
virSnicBF2InterfaceDetach(virDomainDefPtr def,
                          virDomainNetDefPtr net)
{
    g_autofree char *bdfstr = NULL;
    char port_uuid[VIR_UUID_STRING_BUFLEN];
    int ret = 0;
    virSNICDevStatus status = 0;

    if (!net->data.snic.vf_addr) {
        return ret;
    }

    if (!virSnicBF2CheckStatus()) {
        /* Don't detach from vdpa and snic-agent*/
        status = VIR_SNIC_DEV_STATUS_VDPA_DANGLING |
                 VIR_SNIC_DEV_STATUS_AGENT_DANGLING;
        ret = -1;
        goto bail_out;
    }

    virUUIDFormat(net->data.snic.uuid, port_uuid);
    bdfstr = virPCIDeviceAddressAsString(net->data.snic.vf_addr);
    if (virSnicBF2DelVdpaVf(net->data.snic.vhu->data.nix.path, bdfstr,
                            def->name, "bf2_net") < 0) {
        status |= VIR_SNIC_DEV_STATUS_VDPA_DANGLING;
        VIR_ERROR(_("Failed to delete net vdpa vf %s for port_uuid %s"),
                    bdfstr, port_uuid);
        ret = -1;
    }
    virDomainNetSetSnicVFState(net, VIR_SNIC_VF_STATE_PROVISIONED);

    if (virSnicBF2DetachUserNetwork(def, net) < 0) {
        status |= VIR_SNIC_DEV_STATUS_AGENT_DANGLING;
        VIR_WARN(_("Failed to detach vf %s for port_uuid %s"), bdfstr, port_uuid);
        ret = -1;
    }
bail_out:
    virSnicBF2DeallocNetworkVF(def, net, status);
    virDomainNetSetSnicVFState(net, VIR_SNIC_VF_STATE_NONE);
    return ret;
}


static int
virSnicBF2StorageAttach(const virDomainDefPtr def, virDomainDiskDefPtr disk)
{
    int ret;
   g_autofree char *bdfstr = NULL;
   virStorageSourceSNICDefPtr snic;
   char attach_uuid[VIR_UUID_STRING_BUFLEN];
   virSNICDevStatus status = 0;

   if (!disk->src) {
       return -1;
   }

   if (!virSnicBF2CheckStatus()) {
       return -1;
   }

   snic = disk->src->snic;
   virUUIDFormat(snic->attachmentid, attach_uuid);
   if (virDomainDiskGetSnicVFState(disk)) {
       virReportError(VIR_ERR_INTERNAL_ERROR,
                      _("Snic block device '%s' is already attached"), attach_uuid);
       return -1;
   }

   if (virSnicBF2AllocDiskVF(def, disk) < 0) {
       return -1;
   }
   virDomainDiskSetSnicVFState(disk, VIR_SNIC_VF_STATE_ALLOCATED);

   bdfstr = virPCIDeviceAddressAsString(snic->vf_addr);
   VIR_INFO(_("Allocate SNIC VF %s for attachmentid %s"), bdfstr, attach_uuid);
   if (virSnicBF2AttachVolume(def, disk) < 0) {
       virReportError(VIR_ERR_INTERNAL_ERROR,
               _("Failed to attach vf for attachmentid %s"), attach_uuid);
       goto cleanup;
   }
   virDomainDiskSetSnicVFState(disk, VIR_SNIC_VF_STATE_PROVISIONED);

   ret = virSnicBF2AddVdpaVf(disk->src->vhostuser->data.nix.path, bdfstr,
                             def->name, "bf2_blk");
   if (ret < 0) {
       goto cleanup;
   }
   virDomainDiskSetSnicVFState(disk, VIR_SNIC_VF_STATE_CONNECTED);
   return 0;

cleanup:
   if (virDomainDiskGetSnicVFState(disk) >= VIR_SNIC_VF_STATE_PROVISIONED) {
       if (virSnicBF2DetachVolume(def, disk) < 0) {
           status |= VIR_SNIC_DEV_STATUS_AGENT_DANGLING;
           VIR_WARN(_("Failed to detach vf %s for attachmentid %s"), bdfstr, attach_uuid);
       }
   }
   if (virDomainDiskGetSnicVFState(disk) >= VIR_SNIC_VF_STATE_ALLOCATED) {
       virSnicBF2DeallocDiskVF(def, disk, status);
   }
   virDomainDiskSetSnicVFState(disk, VIR_SNIC_VF_STATE_NONE);
   return -1;
}


static int
virSnicBF2StorageDetach(virDomainDefPtr def, virDomainDiskDefPtr disk)
{
    virStorageSourceSNICDefPtr snic = disk->src->snic;
    g_autofree char *bdfstr = NULL;
    char attach_uuid[VIR_UUID_STRING_BUFLEN];
    virSNICDevStatus status = 0;
    int ret = 0;

    if (!disk->src) {
        return -1;
    }
    if (!snic || !snic->vf_addr) {
        return ret;
    }

    if (!virSnicBF2CheckStatus()) {
        /* Don't detach from vdpa and snic-agent*/
        status = VIR_SNIC_DEV_STATUS_VDPA_DANGLING |
                 VIR_SNIC_DEV_STATUS_AGENT_DANGLING;
        ret = -1;
        goto bail_out;
    }

    bdfstr = virPCIDeviceAddressAsString(snic->vf_addr);
    if (virSnicBF2DelVdpaVf(disk->src->vhostuser->data.nix.path, bdfstr,
                            def->name, "bf2_blk") < 0) {
        status |= VIR_SNIC_DEV_STATUS_VDPA_DANGLING;
        VIR_ERROR(_("Failed to delete disk vdpa vf %s"), bdfstr);
        ret = -1;
    }
    virDomainDiskSetSnicVFState(disk, VIR_SNIC_VF_STATE_PROVISIONED);

    if (virSnicBF2DetachVolume(def, disk) < 0) {
        virUUIDFormat(snic->attachmentid, attach_uuid);
        status |= VIR_SNIC_DEV_STATUS_AGENT_DANGLING;
        VIR_WARN(_("Failed to detach vf %s for attachmentid %s"), bdfstr, attach_uuid);
        ret = -1;
    }
bail_out:
    virSnicBF2DeallocDiskVF(def, disk, status);
    virDomainDiskSetSnicVFState(disk, VIR_SNIC_VF_STATE_NONE);
    return ret;
}


static int
virSnicBF2StorageResize(const virDomainDefPtr def G_GNUC_UNUSED,
                        virDomainDiskDefPtr disk,
                        unsigned long long new_size)
{
    virSnicDevObjPtr sdevObj = NULL;
    virStorageSourceSNICDefPtr snic = disk->src->snic;
    unsigned long long new_size_g = new_size >> 30;
    char uuid[VIR_UUID_STRING_BUFLEN];
    int ret;

    if (!virSnicBF2CheckStatus()) {
        return -1;
    }

    virUUIDFormat(snic->attachmentid, uuid);
    sdevObj = virSnicDevObjListLookupByUUID(bf2State.snic_devs, uuid);
    if (!sdevObj) {
        VIR_WARN(_("No snicdevobj exist for disk %s"), uuid);
        return 0;
    }

    ret = SnicAgentResizeVolume(sdevObj->u.diskdef, new_size_g);
    virSnicDevObjEndAPI(&sdevObj);
    return ret;
}


struct snicDriver snicDriverBF2 = {
    .name = SNIC_DRIVER_BF2_NAME,
    .xmldesc           = virSnicBF2GetXMLDesc,
    .interfaceAttach   = virSnicBF2InterfaceAttach,
    .interfaceDetach   = virSnicBF2InterfaceDetach,
    .storageAttach     = virSnicBF2StorageAttach,
    .storageDetach     = virSnicBF2StorageDetach,
    .storageResize      = virSnicBF2StorageResize,
};

struct virSnicStateDriver snicStateDriverBF2 = {
    .name = SNIC_DRIVER_BF2_NAME,
    .stateInitialize = virSnicBF2Initialize,
    .stateCleanup    = virSnicBF2Cleanup,
};

int virSnicBF2RegisterDriver(void)
{
    if (virSnicBF2Probe(NULL) < 0) {
        VIR_INFO("No snic bf2 driver probed");
        return -1;
    }
    return virSnicRegisterDriver(&snicDriverBF2, &snicStateDriverBF2);
}

virSnicDevObjListPtr virSnicBF2GetSnicDevObjList(void)
{
    return bf2State.snic_devs;
}
