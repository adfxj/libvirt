/*
 * qemu_snic.c: QEMU snic helper functions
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

#include "qemu_snic.h"
#include "virlog.h"
#include "viralloc.h"
#include "snic/snic.h"
#include "conf/domain_conf.h"

#define VIR_FROM_THIS VIR_FROM_QEMU

VIR_LOG_INIT("qemu.qemu_snic");


static int
qemuSnicDetachStorage(const virDomainDef *def,
                      virDomainDiskDefPtr disk)
{
    virStorageSourceSNICDefPtr snic = disk->src->snic;
    char attach_uuid[VIR_UUID_STRING_BUFLEN];
    g_autofree char *bdfstr = NULL;
    int ret = 0;

    bdfstr = virPCIDeviceAddressAsString(snic->vf_addr);

    if (virSnicDetachVolume((const virDomainDefPtr)def, disk) < 0) {
        virUUIDFormat(snic->attachmentid, attach_uuid);
        VIR_WARN(_("Failed to detach vf %s for attachmentid %s"), bdfstr, attach_uuid);
        ret = -1;
    }
    virSnicDeallocDiskVF(def, disk);
    virDomainDiskSetSnicVFState(disk, VIR_SNIC_VF_STATE_NONE);
    return ret;
}


int
qemuSnicStartInterface(virDomainDefPtr def,
                       virDomainNetDefPtr net)
{
    return virSnicInterfaceAttach(def, net);
}

int
qemuSnicDestroyInterface(virDomainDefPtr def,
                         virDomainNetDefPtr net)
{
    return virSnicInterfaceDetach(def, net);
}

int
qemuSnicStartStorage(const virDomainDef *def,
                     virDomainDiskDefPtr disk)
{
    return virSnicStorageAttach((const virDomainDefPtr)def, disk);
}


int
qemuSnicDestroyStorage(virDomainDefPtr def,
                       virDomainDiskDefPtr disk)
{
    virStorageSourceSNICDefPtr snic = disk->src->snic;
    g_autofree char *bdfstr = NULL;
    int ret = 0;

    if (!disk->src) {
        return -1;
    }

    if (!snic->vf_addr) {
        return ret;
    }

    bdfstr = virPCIDeviceAddressAsString(snic->vf_addr);
    if (virSnicDelVdpaVf(disk->src->vhostuser->data.nix.path, bdfstr) < 0) {
        VIR_ERROR(_("Failed to delete disk vdpa vf %s"), bdfstr);
        ret = -1;
    }

    virDomainDiskSetSnicVFState(disk, VIR_SNIC_VF_STATE_PROVISIONED);

    if (qemuSnicDetachStorage(def, disk) < 0) {
        ret = -1;
    }

    return ret;
}
