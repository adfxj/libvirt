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
qemuSnicAllocatNetworkVF(virDomainDefPtr def,
                         virDomainNetDefPtr net)
{
    if (!virDomainNetGetSnicVFState(net)) {
        if (virSnicAllocNetworkVF(def, net) < 0) {
            return -1;
        }
        virDomainNetSetSnicVFState(net, VIR_SNIC_VF_STATE_ALLOCATED);
    }

    return 0;
}

static int
qemuSnicAllocatDiskVF(const virDomainDef *def,
                      virDomainDiskDefPtr disk)
{
    if (!virDomainDiskGetSnicVFState(disk)) {
        if (virSnicAllocDiskVF(def, disk) < 0) {
            return -1;
        }
        virDomainDiskSetSnicVFState(disk, VIR_SNIC_VF_STATE_ALLOCATED);
    }

    return 0;
}

static int
qemuSnicAttachInterface(virDomainDefPtr def,
                        virDomainNetDefPtr net)
{
    char port_uuid[VIR_UUID_STRING_BUFLEN];
    char *bdfstr = NULL;

    if (qemuSnicAllocatNetworkVF(def, net) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       _("No available SNIC NET VF found"));
        return -1;
    }

    if (net->data.snic.vf_addr) {
        if (!virSnicNetVFExist(net->data.snic.vf_addr)) {
            bdfstr = virPCIDeviceAddressAsString(net->data.snic.vf_addr);
            VIR_WARN(_("SNIC NET VF '%s' not found"), bdfstr);
            VIR_FREE(bdfstr);
            virPCIDeviceAddressFree(net->data.snic.vf_addr);
            net->data.snic.vf_addr = NULL;
            return -1;
        }
    }

    virUUIDFormat(net->data.snic.uuid, port_uuid);
    bdfstr = virPCIDeviceAddressAsString(net->data.snic.vf_addr);
    VIR_INFO(_("Allocate SNIC VF %s for port_uuid %s"), bdfstr, port_uuid);
    VIR_FREE(bdfstr);
    if (virSnicAttachUserNetwork(def, net) < 0) {
        virSnicDeallocNetworkVF(def, net);
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       _("Failed to attach vf for port_uuid %s"), port_uuid);
        return -1;
    }
    return 0;
}


static int
qemuSnicDetachInterface(virDomainDefPtr def,
                        virDomainNetDefPtr net)
{
    int ret = 0;
    g_autofree char *bdfstr = NULL;
    char port_uuid[VIR_UUID_STRING_BUFLEN];

    bdfstr = virPCIDeviceAddressAsString(net->data.snic.vf_addr);
    if (virSnicDetachUserNetwork(def, net) < 0) {
        virUUIDFormat(net->data.snic.uuid, port_uuid);
        VIR_WARN(_("Failed to detach vf %s for port_uuid %s"), bdfstr, port_uuid);
        ret = -1;
    }
    virSnicDeallocNetworkVF(def, net);
    virDomainNetSetSnicVFState(net, VIR_SNIC_VF_STATE_NONE);
    return ret;
}


static int
qemuSnicAttachStorage(const virDomainDef *def,
                      virDomainDiskDefPtr disk)
{
    virStorageSourceSNICDefPtr snic = disk->src->snic;
    char attach_uuid[VIR_UUID_STRING_BUFLEN];
    char *bdfstr = NULL;

    if (qemuSnicAllocatDiskVF(def, disk) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       _("No available SNIC BLK VF found"));
        return -1;
    }

    if (snic->vf_addr) {
        if (!virSnicDiskVFExist(snic->vf_addr)) {
            bdfstr = virPCIDeviceAddressAsString(snic->vf_addr);
            VIR_WARN(_("SNIC BLK VF '%s' not found"), bdfstr);
            VIR_FREE(bdfstr);
            virPCIDeviceAddressFree(snic->vf_addr);
            snic->vf_addr = NULL;
            return -1;
        }
    }

    virUUIDFormat(snic->attachmentid, attach_uuid);
    bdfstr = virPCIDeviceAddressAsString(snic->vf_addr);
    VIR_INFO(_("Allocate SNIC VF %s for attachmentid %s"), bdfstr, attach_uuid);
    VIR_FREE(bdfstr);

    if (virSnicAttachVolume((const virDomainDefPtr)def, disk) < 0) {
        virSnicDeallocDiskVF(def, disk);
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       _("Failed to attach vf for attachmentid %s"), attach_uuid);
        return -1;
    }
    return 0;
}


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
    int ret;
    g_autofree char *bdfstr = NULL;

    if (qemuSnicAttachInterface(def, net) < 0) {
        return -1;
    }
    virDomainNetSetSnicVFState(net, VIR_SNIC_VF_STATE_PROVISIONED);

    bdfstr = virPCIDeviceAddressAsString(net->data.snic.vf_addr);
    ret = virSnicAddVdpaVf(net->data.snic.vhu->data.nix.path, bdfstr);
    if (ret < 0) {
        qemuSnicDetachInterface(def, net);
        return -1;
    }

    virDomainNetSetSnicVFState(net, VIR_SNIC_VF_STATE_CONNECTED);

    return 0;
}

int
qemuSnicDestroyInterface(virDomainDefPtr def,
                         virDomainNetDefPtr net)
{
    g_autofree char *bdfstr = NULL;
    int ret = 0;

    if (!net->data.snic.vf_addr) {
        return ret;
    }

    bdfstr = virPCIDeviceAddressAsString(net->data.snic.vf_addr);
    if (virSnicDelVdpaVf(net->data.snic.vhu->data.nix.path, bdfstr) < 0) {
        VIR_ERROR(_("Failed to delete net vdpa vf %s"), bdfstr);
        ret = -1;
    }

    virDomainNetSetSnicVFState(net, VIR_SNIC_VF_STATE_PROVISIONED);

    if (qemuSnicDetachInterface(def, net) < 0) {
        ret = -1;
    }

    return ret;
}

int
qemuSnicStartStorage(const virDomainDef *def,
                     virDomainDiskDefPtr disk)
{
    int ret;
    g_autofree char *bdfstr = NULL;

    if (!disk->src) {
        return -1;
    }

    if (qemuSnicAttachStorage(def, disk) < 0) {
        return -1;
    }
    virDomainDiskSetSnicVFState(disk, VIR_SNIC_VF_STATE_PROVISIONED);

    bdfstr = virPCIDeviceAddressAsString(disk->src->snic->vf_addr);
    ret = virSnicAddVdpaVf(disk->src->vhostuser->data.nix.path, bdfstr);
    if (ret < 0) {
        qemuSnicDetachStorage(def, disk);
        return -1;
    }

    virDomainDiskSetSnicVFState(disk, VIR_SNIC_VF_STATE_CONNECTED);

    return 0;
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
