/*
 * cpu_mips64.c: CPU driver for 64-bit MIPS CPUs
 *
 * Copyright (C) 2013 Red Hat, Inc.
 * Copyright (C) IBM Corporation, 2010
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
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/types.h>

#include <fcntl.h>
#include <unistd.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/resource.h>

#include "virlog.h"
#include "viralloc.h"
#include "cpu.h"
#include "virstring.h"
#include "cpu_map.h"
#include "virbuffer.h"

#define VIR_FROM_THIS VIR_FROM_CPU

VIR_LOG_INIT("cpu.cpu_mips64");

static const virArch archs[] = { VIR_ARCH_MIPS64, VIR_ARCH_MIPS64EL };

struct mips64_vendor {
    char *name;
};

struct mips64_model {
    char *name;
    const struct mips64_vendor *vendor;
    virCPUmips64Data data;
};

struct mips64_map {
    size_t nvendors;
    struct mips64_vendor **vendors;
    size_t nmodels;
    struct mips64_model **models;
};

static void
mips64DataClear(virCPUmips64Data *data)
{
    if (!data)
        return;

    VIR_FREE(data->prid);
}

static int
mips64DataCopy(virCPUmips64Data *dst, const virCPUmips64Data *src)
{
    size_t i;

    dst->prid = g_new0(virCPUmips64Prid, src->len);
    dst->len = src->len;

    for (i = 0; i < src->len; i++) {
        dst->prid[i].value = src->prid[i].value;
        dst->prid[i].mask = src->prid[i].mask;
    }

    return 0;
}

static void
mips64VendorFree(struct mips64_vendor *vendor)
{
    if (!vendor)
        return;

    VIR_FREE(vendor->name);
    VIR_FREE(vendor);
}

static struct mips64_vendor *
mips64VendorFind(const struct mips64_map *map,
                const char *name)
{
    size_t i;

    for (i = 0; i < map->nvendors; i++) {
        if (STREQ(map->vendors[i]->name, name))
            return map->vendors[i];
    }

    return NULL;
}

static void
mips64ModelFree(struct mips64_model *model)
{
    if (!model)
        return;

    mips64DataClear(&model->data);
    VIR_FREE(model->name);
    VIR_FREE(model);
}

static struct mips64_model *
mips64ModelCopy(const struct mips64_model *model)
{
    struct mips64_model *copy;

    copy = g_new0(struct mips64_model, 1);
    copy->name = g_strdup(model->name);

    if (mips64DataCopy(&copy->data, &model->data) < 0)
        goto error;

    copy->vendor = model->vendor;

    return copy;

 error:
    mips64ModelFree(copy);
    return NULL;
}

static struct mips64_model *
mips64ModelFind(const struct mips64_map *map,
               const char *name)
{
    size_t i;

    for (i = 0; i < map->nmodels; i++) {
        if (STREQ(map->models[i]->name, name))
            return map->models[i];
    }

    return NULL;
}

static struct mips64_model *
mips64ModelFindPrid(const struct mips64_map *map,
                  uint32_t prid)
{
    size_t i;
    size_t j;

    for (i = 0; i < map->nmodels; i++) {
        struct mips64_model *model = map->models[i];
        for (j = 0; j < model->data.len; j++) {
            if ((prid & model->data.prid[j].mask) == model->data.prid[j].value)
                return model;
        }
    }

    return NULL;
}

static struct mips64_model *
mips64ModelFromCPU(const virCPUDef *cpu,
                  const struct mips64_map *map)
{
    struct mips64_model *model;

    if (!cpu->model) {
        virReportError(VIR_ERR_INVALID_ARG, "%s",
                       _("no CPU model specified"));
        return NULL;
    }

    if (!(model = mips64ModelFind(map, cpu->model))) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       _("Unknown CPU model %s"), cpu->model);
        return NULL;
    }

    return mips64ModelCopy(model);
}

static void
mips64MapFree(struct mips64_map *map)
{
    size_t i;

    if (!map)
        return;

    for (i = 0; i < map->nmodels; i++)
        mips64ModelFree(map->models[i]);
    VIR_FREE(map->models);

    for (i = 0; i < map->nvendors; i++)
        mips64VendorFree(map->vendors[i]);
    VIR_FREE(map->vendors);

    VIR_FREE(map);
}

static int
mips64VendorParse(xmlXPathContextPtr ctxt ATTRIBUTE_UNUSED,
                 const char *name,
                 void *data)
{
    struct mips64_map *map = data;
    struct mips64_vendor *vendor;
    int ret = -1;

    vendor = g_new0(struct mips64_vendor, 1);
    vendor->name = g_strdup(name);

    if (mips64VendorFind(map, vendor->name)) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       _("CPU vendor %s already defined"), vendor->name);
        goto cleanup;
    }

    if (VIR_APPEND_ELEMENT(map->vendors, map->nvendors, vendor) < 0)
        goto cleanup;

    ret = 0;

 cleanup:
    mips64VendorFree(vendor);
    return ret;
}

static int
mips64ModelParse(xmlXPathContextPtr ctxt,
                const char *name,
                void *data)
{
    struct mips64_map *map = data;
    struct mips64_model *model;
    xmlNodePtr *nodes = NULL;
    char *vendor = NULL;
    unsigned long prid;
    size_t i;
    int n;
    int ret = -1;

    model = g_new0(struct mips64_model, 1);
    model->name = g_strdup(name);

    if (mips64ModelFind(map, model->name)) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       _("CPU model %s already defined"), model->name);
        goto cleanup;
    }

    if (virXPathBoolean("boolean(./vendor)", ctxt)) {
        vendor = virXPathString("string(./vendor/@name)", ctxt);
        if (!vendor) {
            virReportError(VIR_ERR_INTERNAL_ERROR,
                           _("Invalid vendor element in CPU model %s"),
                           model->name);
            goto cleanup;
        }

        if (!(model->vendor = mips64VendorFind(map, vendor))) {
            virReportError(VIR_ERR_INTERNAL_ERROR,
                           _("Unknown vendor %s referenced by CPU model %s"),
                           vendor, model->name);
            goto cleanup;
        }
    }

    if ((n = virXPathNodeSet("./prid", ctxt, &nodes)) <= 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       _("Missing Prid information for CPU model %s"),
                       model->name);
        goto cleanup;
    }

    model->data.prid = g_new0(virCPUmips64Prid, n);
    model->data.len = n;

    for (i = 0; i < n; i++) {
        ctxt->node = nodes[i];

        if (virXPathULongHex("string(./@value)", ctxt, &prid) < 0) {
            virReportError(VIR_ERR_INTERNAL_ERROR,
                           _("Missing or invalid Prid value in CPU model %s"),
                           model->name);
            goto cleanup;
        }
        model->data.prid[i].value = prid;

        if (virXPathULongHex("string(./@mask)", ctxt, &prid) < 0) {
            virReportError(VIR_ERR_INTERNAL_ERROR,
                           _("Missing or invalid PVR mask in CPU model %s"),
                           model->name);
            goto cleanup;
        }
        model->data.prid[i].mask = prid;
    }

    if (VIR_APPEND_ELEMENT(map->models, map->nmodels, model) < 0)
        goto cleanup;

    ret = 0;

 cleanup:
    mips64ModelFree(model);
    VIR_FREE(vendor);
    VIR_FREE(nodes);
    return ret;
}

static struct mips64_map *
mips64LoadMap(void)
{
    struct mips64_map *map;

    map = g_new0(struct mips64_map, 1);

    if (cpuMapLoad("mips64", mips64VendorParse, NULL, mips64ModelParse, map) < 0)
        goto error;

    return map;

 error:
    mips64MapFree(map);
    return NULL;
}

static virCPUDataPtr
mips64MakeCPUData(virArch arch,
                 virCPUmips64Data *data)
{
    virCPUDataPtr cpuData;

    cpuData = g_new0(virCPUData, 1);
    cpuData->arch = arch;

    if (mips64DataCopy(&cpuData->data.mips64, data) < 0)
        VIR_FREE(cpuData);

    return cpuData;
}

static virCPUCompareResult
mips64Compute(virCPUDefPtr host,
             const virCPUDef *other,
             virCPUDataPtr *guestData,
             char **message)
{
    struct mips64_map *map = NULL;
    struct mips64_model *host_model = NULL;
    struct mips64_model *guest_model = NULL;
    virCPUDefPtr cpu = NULL;
    virCPUCompareResult ret = VIR_CPU_COMPARE_ERROR;
    virArch arch;
    size_t i;

    /* Ensure existing configurations are handled correctly */
    if (!(cpu = virCPUDefCopy(other)))
        goto cleanup;

    if (cpu->arch != VIR_ARCH_NONE) {
        bool found = false;

        for (i = 0; i < G_N_ELEMENTS(archs); i++) {
            if (archs[i] == cpu->arch) {
                found = true;
                break;
            }
        }

        if (!found) {
            VIR_DEBUG("CPU arch %s does not match host arch",
                      virArchToString(cpu->arch));
            if (message)
                *message = g_strdup_printf(_("CPU arch %s does not match host arch"), virArchToString(cpu->arch));

            ret = VIR_CPU_COMPARE_INCOMPATIBLE;
            goto cleanup;
        }
        arch = cpu->arch;
    } else {
        arch = host->arch;
    }

    if (cpu->vendor &&
        (!host->vendor || STRNEQ(cpu->vendor, host->vendor))) {
        VIR_DEBUG("host CPU vendor does not match required CPU vendor %s",
                  cpu->vendor);
        if (message)
            *message = g_strdup_printf(_("host CPU vendor does not match required CPU vendor %s"), cpu->vendor);

        ret = VIR_CPU_COMPARE_INCOMPATIBLE;
        goto cleanup;
    }

    if (!(map = mips64LoadMap()))
        goto cleanup;

    /* Host CPU information */
    if (!(host_model = mips64ModelFromCPU(host, map)))
        goto cleanup;

    if (cpu->type == VIR_CPU_TYPE_GUEST) {
        /* Guest CPU information */
        switch (cpu->mode) {
        case VIR_CPU_MODE_HOST_MODEL:
        case VIR_CPU_MODE_HOST_PASSTHROUGH:
            /* host-model and host-passthrough:
             * the guest CPU is the same as the host */
            guest_model = mips64ModelCopy(host_model);
            break;

        case VIR_CPU_MODE_CUSTOM:
            /* custom:
             * look up guest CPU information */
            guest_model = mips64ModelFromCPU(cpu, map);
            break;
        }
    } else {
        /* Other host CPU information */
        guest_model = mips64ModelFromCPU(cpu, map);
    }

    if (!guest_model)
        goto cleanup;

    if (STRNEQ(guest_model->name, host_model->name)) {
        VIR_DEBUG("host CPU model does not match required CPU model %s",
                  guest_model->name);
        if (message)
            *message = g_strdup_printf(_("host CPU model does not match required CPU model %s"), guest_model->name);

        ret = VIR_CPU_COMPARE_INCOMPATIBLE;
        goto cleanup;
    }

    if (guestData)
        if (!(*guestData = mips64MakeCPUData(arch, &guest_model->data)))
            goto cleanup;

    ret = VIR_CPU_COMPARE_IDENTICAL;

 cleanup:
    virCPUDefFree(cpu);
    mips64MapFree(map);
    mips64ModelFree(host_model);
    mips64ModelFree(guest_model);
    return ret;
}

static virCPUCompareResult
virCPUmips64Compare(virCPUDefPtr host,
                   virCPUDefPtr cpu,
                   bool failIncompatible)
{
    virCPUCompareResult ret;
    char *message = NULL;

    if (!host || !host->model) {
        if (failIncompatible) {
            virReportError(VIR_ERR_CPU_INCOMPATIBLE, "%s",
                           _("unknown host CPU"));
        } else {
            VIR_WARN("unknown host CPU");
            ret = VIR_CPU_COMPARE_INCOMPATIBLE;
        }
        return -1;
    }

    ret = mips64Compute(host, cpu, NULL, &message);

    if (failIncompatible && ret == VIR_CPU_COMPARE_INCOMPATIBLE) {
        ret = VIR_CPU_COMPARE_ERROR;
        if (message) {
            virReportError(VIR_ERR_CPU_INCOMPATIBLE, "%s", message);
        } else {
            virReportError(VIR_ERR_CPU_INCOMPATIBLE, NULL);
        }
    }
    VIR_FREE(message);

    return ret;
}

static int
mips64DriverDecode(virCPUDefPtr cpu,
                  const virCPUData *data,
                  virDomainCapsCPUModelsPtr models)
{
    int ret = -1;
    struct mips64_map *map;
    const struct mips64_model *model;

    if (!data || !(map = mips64LoadMap()))
        return -1;

    if (!(model = mips64ModelFindPrid(map, data->data.mips64.prid[0].value))) {
        virReportError(VIR_ERR_OPERATION_FAILED,
                       _("Cannot find CPU model with Prid 0x%08x"),
                       data->data.mips64.prid[0].value);
        goto cleanup;
    }

    if (!virCPUModelIsAllowed(model->name, models)) {
        virReportError(VIR_ERR_CONFIG_UNSUPPORTED,
                       _("CPU model %s is not supported by hypervisor"),
                       model->name);
        goto cleanup;
    }

    cpu->model = g_strdup(model->name);
    if (model->vendor)
        cpu->vendor = g_strdup(model->vendor->name);

    ret = 0;

 cleanup:
    mips64MapFree(map);

    return ret;
}

static void
virCPUmips64DataFree(virCPUDataPtr data)
{
    if (!data)
        return;

    mips64DataClear(&data->data.mips64);
    VIR_FREE(data);
}

#ifdef __mips__
/* This function must set to noinline. Otherwise the arg can not be passed.  */
static int __attribute__((noinline)) loongson_cpucfg (int arg)
{
    register int ret asm ("$2"); 
    register int in asm ("$4") = arg;
    __asm__ __volatile__ (
		".word (0xc8881118)\n\t" /* cpucfg $2,$4.  */
		:
		:"r"(in)
		:
    );

    return ret;
}
#endif

static int fd[2];
static void handler(int signum)
{
    VIR_DEBUG("signum %d\n",signum);
    close(fd[1]);
    exit(1);
}

static int check_cpucfg(void)
{
    pid_t pid;
    int status,ret;
    int support_cpucfg;

    support_cpucfg = 0;
    if (pipe2(fd,O_NONBLOCK) < 0){
        perror("pipe");
        return -1;
    }

    pid = fork();
    if (pid == 0) {
        struct sigaction act;

        act.sa_handler = handler;
        sigaction(SIGILL,&act,NULL);
        close(fd[0]);

#ifdef __mips__
        loongson_cpucfg(0);
#endif
        support_cpucfg = 1;
        ret = write(fd[1],&support_cpucfg,sizeof(support_cpucfg));
        if(ret == -1)
	    VIR_DEBUG("write error!\n");
        close(fd[1]);
        exit(0);
    } else if(pid > 0) {
        close(fd[1]);
        if (waitpid(pid,&status,0) > 0) {
	    ret = read(fd[0],&support_cpucfg,sizeof(support_cpucfg));
	    if(ret == -1)
	        VIR_DEBUG("read error!\n");
        }
        close(fd[0]);
    }
    return support_cpucfg;
}

static int virCPUmips64GetHostPRID(void)
{
    int prid = 0;
    int cpucfg_supported;

    cpucfg_supported = check_cpucfg();

    if(!cpucfg_supported)
	prid = 0x14630d;
#ifdef __mips__
    else
	prid = loongson_cpucfg(0);
#endif

    return prid;
}

static int
virCPUmips64GetHost(virCPUDefPtr cpu,
                   virDomainCapsCPUModelsPtr models)
{
    virCPUDataPtr cpuData = NULL;
    virCPUmips64Data *data;
    int ret = -1;

    if (!(cpuData = virCPUDataNew(archs[0])))
        goto cleanup;

    data = &cpuData->data.mips64;

    data->prid = g_new0(virCPUmips64Prid, 1);
    data->len = 1;

    data->prid[0].value = virCPUmips64GetHostPRID();
    data->prid[0].mask = 0xffff00ul;

    ret = mips64DriverDecode(cpu, cpuData, models);

 cleanup:
    virCPUmips64DataFree(cpuData);
    return ret;
}


static int
virCPUmips64Update(virCPUDefPtr guest,
                  const virCPUDef *host ATTRIBUTE_UNUSED)
{
    /*
     * - host-passthrough doesn't even get here
     * - host-model is used for host CPU running in a compatibility mode and
     *   it needs to remain unchanged
     * - custom doesn't support any optional features, there's nothing to
     *   update
     */

    if (guest->mode == VIR_CPU_MODE_CUSTOM)
        guest->match = VIR_CPU_MATCH_EXACT;

    return 0;
}

static virCPUDefPtr
mips64DriverBaseline(virCPUDefPtr *cpus,
                    unsigned int ncpus,
                    virDomainCapsCPUModelsPtr models ATTRIBUTE_UNUSED,
                    const char **features ATTRIBUTE_UNUSED,
                    bool migratable ATTRIBUTE_UNUSED)
{
    struct mips64_map *map;
    const struct mips64_model *model;
    const struct mips64_vendor *vendor = NULL;
    g_autoptr(virCPUDef) cpu = NULL;
    size_t i;

    if (!(map = mips64LoadMap()))
        goto error;

    if (!(model = mips64ModelFind(map, cpus[0]->model))) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       _("Unknown CPU model %s"), cpus[0]->model);
        goto error;
    }

    for (i = 0; i < ncpus; i++) {
        const struct mips64_vendor *vnd;

        if (STRNEQ(cpus[i]->model, model->name)) {
            virReportError(VIR_ERR_OPERATION_FAILED, "%s",
                           _("CPUs are incompatible"));
            goto error;
        }

        if (!cpus[i]->vendor)
            continue;

        if (!(vnd = mips64VendorFind(map, cpus[i]->vendor))) {
            virReportError(VIR_ERR_OPERATION_FAILED,
                           _("Unknown CPU vendor %s"), cpus[i]->vendor);
            goto error;
        }

        if (model->vendor) {
            if (model->vendor != vnd) {
                virReportError(VIR_ERR_OPERATION_FAILED,
                               _("CPU vendor %s of model %s differs from "
                                 "vendor %s"),
                               model->vendor->name, model->name,
                               vnd->name);
                goto error;
            }
        } else if (vendor) {
            if (vendor != vnd) {
                virReportError(VIR_ERR_OPERATION_FAILED, "%s",
                               _("CPU vendors do not match"));
                goto error;
            }
        } else {
            vendor = vnd;
        }
    }

    cpu = virCPUDefNew();
    cpu->model = g_strdup(model->name);

    if (vendor)
        cpu->vendor = g_strdup(vendor->name);

    cpu->type = VIR_CPU_TYPE_GUEST;
    cpu->match = VIR_CPU_MATCH_EXACT;
    cpu->fallback = VIR_CPU_FALLBACK_FORBID;

 cleanup:
    mips64MapFree(map);

    return g_steal_pointer(&cpu);

 error:
    goto cleanup;
}

static int
virCPUmips64DriverGetModels(char ***models)
{
    struct mips64_map *map;
    size_t i;
    int ret = -1;

    if (!(map = mips64LoadMap()))
        goto error;

    if (models) {
        *models = g_new0(char*, map->nmodels + 1);

        for (i = 0; i < map->nmodels; i++) {
            (*models)[i] = g_strdup(map->models[i]->name);
        }
    }

    ret = map->nmodels;

 cleanup:
    mips64MapFree(map);
    return ret;

 error:
    goto cleanup;
}

struct cpuArchDriver cpuDriverMIPS64 = {
    .name       = "mips64",
    .arch       = archs,
    .narch      = G_N_ELEMENTS(archs),
    .compare    = virCPUmips64Compare,
    .decode     = mips64DriverDecode,
    .encode     = NULL,
    .dataFree   = virCPUmips64DataFree,
    .getHost    = virCPUmips64GetHost,
    .baseline   = mips64DriverBaseline,
    .update     = virCPUmips64Update,
    .getModels  = virCPUmips64DriverGetModels,
};

