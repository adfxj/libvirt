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
#include "virstring.h"
#include "virlog.h"
#include "vircommand.h"

#define VIR_FROM_THIS VIR_FROM_SNIC
#define BF2_MST "/usr/bin/mst"
#define BF2_DEV "/dev/mst/mt41686_pciconf0"

VIR_LOG_INIT("snic.snic_bf2");

static int
virSnicBF2Probe(struct snicDriver *drv)
{
    g_autoptr(virCommand) cmd = NULL;
    int status = 0;

    drv = drv;

    if (!virFileExists(BF2_MST)) {
        return -1;
    }

    cmd = virCommandNew(BF2_MST);
    virCommandAddArg(cmd, "start");

    if (virCommandRun(cmd, &status) < 0)
        return -1;

    if (status != 0) {
        VIR_DEBUG("mst %s exited with status %d", BF2_MST, status);
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       _("Failed to start %s for probing snic"), BF2_MST);
        return -1;
    }

    if (!virFileExists(BF2_DEV)) {
        return -1;
    }

    return 0;
}

static char *
virSnicBF2FormatXML(virSnicDataPtr snic)
{
    int i = 0;
    g_auto(virBuffer) buf = VIR_BUFFER_INITIALIZER;

    if (!snic)
        return NULL;

    virBufferAsprintf(&buf, "<snic type='%s'>\n", snic->drv->name);
    virBufferAdjustIndent(&buf, 2);

    virBufferAsprintf(&buf, "<queue maxCount='%u' availCount='%u' numa='%u'>\n",
                       snic->queue_max, snic->queue_avail, snic->numa);
    for (i = 0; snic->pfs && i < snic->pf_num; i++) {
        virSnicPFDataPtr pf = &((snic->pfs)[i]);
        virBufferAsprintf(&buf, "<physical_function domain='0x%04x' "
                          "bus='0x%02x' slot='0x%02x' function='0x%d' "
                          "type='%s' vfCount='%u' vfAvail='%u'/>\n",
                           pf->domain, pf->bus, pf->slot, pf->function,
                           pf->type ? "virt-blk" : "virt-net", pf->vf_count,
                           pf->vf_avail);
    }

    virBufferAdjustIndent(&buf, -2);
    virBufferAddLit(&buf, "</snic>\n");

    return virBufferContentAndReset(&buf);
}

static char *
virSnicBF2GetXMLDesc(struct snicDriver *drv)
{
    virSnicData snic;

    drv = drv;
    memset(&snic, 0, sizeof(snic));
    snic.drv = &snicDriverBF2;

    /* todo: query snic resource from snic-agent */
    snic.numa = 0;
    snic.pf_num = 2;
    snic.queue_max = 2048;
    snic.queue_avail = 2040;

    if (VIR_ALLOC_VAR(snic.pfs, virSnicPFData, snic.pf_num) < 0) {
        return NULL;
    }
    snic.pfs[0].id = 0;
    snic.pfs[0].domain = 0;
    snic.pfs[0].bus = 0;
    snic.pfs[0].slot = 20;
    snic.pfs[0].function = 0;
    snic.pfs[0].type = 0;
    snic.pfs[0].vf_count = 126;
    snic.pfs[0].vf_avail = 125;

    snic.pfs[1].id = 1;
    snic.pfs[1].domain = 0;
    snic.pfs[1].bus = 0;
    snic.pfs[1].slot = 22;
    snic.pfs[1].function = 0;
    snic.pfs[1].type = 1;
    snic.pfs[1].vf_count = 126;
    snic.pfs[1].vf_avail = 124;

    return virSnicBF2FormatXML(&snic);
}

struct snicDriver snicDriverBF2 = {
    .name = "BF2",
    .probe      =  virSnicBF2Probe,
    .xmldesc    =  virSnicBF2GetXMLDesc,
};
