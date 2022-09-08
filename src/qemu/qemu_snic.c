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


static void
qemuSnicSetInterfaceFeature(virSNICNetDefPtr snicnet,
                            const char *feature,
                            const virTristateSwitch value)
{
    if (value == VIR_TRISTATE_SWITCH_ON) {
        snicnet->enabled_features[snicnet->num_enabled_features] = g_strdup(feature);
        snicnet->num_enabled_features++;
    } else if (value == VIR_TRISTATE_SWITCH_OFF) {
        snicnet->disabled_features[snicnet->num_disabled_features] = g_strdup(feature);
        snicnet->num_disabled_features++;
    }
}


static int
qemuSnicDetachInterface(virQEMUDriverPtr driver G_GNUC_UNUSED,
                        virDomainNetDefPtr net)
{
    char port_uuid[VIR_UUID_STRING_BUFLEN];
    char macaddr[VIR_MAC_STRING_BUFLEN];

    virUUIDFormat(net->data.snic.uuid, port_uuid);
    virMacAddrFormat(&net->mac, macaddr);
    /*
     * FIXME: fix port_name
     */
    if (virSnicDetachUserNetwork(port_uuid, port_uuid, macaddr) < 0) {
        VIR_ERROR(_("Failed to detach snic interface %s"), port_uuid);
        return -1;
    }

    return 0;
}


static int
qemuSnicAllocatNetworkVF(virDomainDefPtr def,
                         virDomainNetDefPtr net)
{
    if (!virDomainNetGetSnicVFState(net)) {
        net->data.snic.vf_addr = virSnicAllocNetworkVF(def);
        virDomainNetSetSnicVFState(net, VIR_SNIC_VF_STATE_ALLOCATED);
    }

    if (!net->data.snic.vf_addr)
        return -1;

    return 0;
}

static int
qemuSnicAttachInterface(virQEMUDriverPtr driver G_GNUC_UNUSED,
                        virDomainDefPtr def,
                        virDomainNetDefPtr net)
{
    virSNICNetDefPtr snicnet = NULL;
    char *bdfstr = NULL;

    if (qemuSnicAllocatNetworkVF(def, net) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       _("No available SNIC VF found"));
        return -1;
    }

    if (net->data.snic.vf_addr) {
        if (!virSnicVFExist(net->data.snic.vf_addr)) {
            bdfstr = virPCIDeviceAddressAsString(net->data.snic.vf_addr);
            VIR_WARN(_("SNIC VF '%s' not found"), bdfstr);
            VIR_FREE(bdfstr);
            virPCIDeviceAddressFree(net->data.snic.vf_addr);
            net->data.snic.vf_addr = NULL;
        }
    }

    snicnet = g_new0(virSNICNetDef, 1);
    virUUIDFormat(net->data.snic.uuid, snicnet->port_uuid);

    bdfstr = virPCIDeviceAddressAsString(net->data.snic.vf_addr);
    VIR_INFO(_("Allocate SNIC VF %s for port_uuid %s"), bdfstr, snicnet->port_uuid);
    VIR_FREE(bdfstr);

    /*
     * FIXME: Generate port name
     */
    snicnet->port_name = g_strdup(snicnet->port_uuid);
    virMacAddrFormat(&net->mac, snicnet->macaddr);

    snicnet->queue_num = net->driver.virtio.queues;
    snicnet->queue_size = net->driver.virtio.tx_queue_size > net->driver.virtio.rx_queue_size ?
            net->driver.virtio.tx_queue_size : net->driver.virtio.rx_queue_size;

    snicnet->mtu = net->mtu;
    if (net->vlan.nTags > 0) {
        snicnet->vlan_id = net->vlan.tag[0];
    }

    virPCIDeviceAddressCopy(&(snicnet->vf_addr), net->data.snic.vf_addr);

    qemuSnicSetInterfaceFeature(snicnet, "csum", net->driver.virtio.host.csum);
    qemuSnicSetInterfaceFeature(snicnet, "gso", net->driver.virtio.host.gso);
    qemuSnicSetInterfaceFeature(snicnet, "host_tso4", net->driver.virtio.host.tso4);
    qemuSnicSetInterfaceFeature(snicnet, "host_tso6", net->driver.virtio.host.tso6);
    qemuSnicSetInterfaceFeature(snicnet, "host_ecn", net->driver.virtio.host.ecn);
    qemuSnicSetInterfaceFeature(snicnet, "host_ufo", net->driver.virtio.host.ufo);
    qemuSnicSetInterfaceFeature(snicnet, "mrg_rxbuf", net->driver.virtio.host.mrg_rxbuf);

    qemuSnicSetInterfaceFeature(snicnet, "guest_csum", net->driver.virtio.guest.csum);
    qemuSnicSetInterfaceFeature(snicnet, "guest_tso4", net->driver.virtio.guest.tso4);
    qemuSnicSetInterfaceFeature(snicnet, "guest_tso6", net->driver.virtio.guest.tso6);
    qemuSnicSetInterfaceFeature(snicnet, "guest_ecn", net->driver.virtio.guest.ecn);
    qemuSnicSetInterfaceFeature(snicnet, "guest_ufo", net->driver.virtio.guest.ufo);

    if (virSnicAttachUserNetwork(snicnet) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       _("Failed to attach vf for port_uuid %s"), snicnet->port_uuid);
        return -1;
    }
    return 0;
}

int
qemuSnicStartInterface(virQEMUDriverPtr driver,
                       virDomainDefPtr def,
                       virDomainNetDefPtr net)
{
    int ret;
    g_autofree char *bdfstr = NULL;

    if (qemuSnicAttachInterface(driver, def, net) < 0) {
        return -1;
    }

    virDomainNetSetSnicVFState(net, VIR_SNIC_VF_STATE_PROVISIONED);

    bdfstr = virPCIDeviceAddressAsString(net->data.snic.vf_addr);
    ret = virSnicAddVdpaVf(net->data.snic.vhu->data.nix.path, bdfstr);
    if (ret < 0) {
        char port_uuid[VIR_UUID_STRING_BUFLEN];
        virUUIDFormat(net->data.snic.uuid, port_uuid);
        if (qemuSnicDetachInterface(driver, net) < 0) {
            VIR_WARN(_("Failed to detach vf %s for port_uuid %s"), bdfstr, port_uuid);
        }
        return -1;
    }

    virDomainNetSetSnicVFState(net, VIR_SNIC_VF_STATE_CONNECTED);

    return 0;
}

int
qemuSnicDestroyInterface(virQEMUDriverPtr driver G_GNUC_UNUSED,
                         virDomainNetDefPtr net)
{
    g_autofree char *bdfstr = NULL;
    int ret = 0;

    bdfstr = virPCIDeviceAddressAsString(net->data.snic.vf_addr);
    if (virSnicDelVdpaVf(net->data.snic.vhu->data.nix.path, bdfstr) < 0) {
        VIR_ERROR(_("Failed to delete vdpa vf %s"), bdfstr);
        ret = -1;
    }

    virDomainNetSetSnicVFState(net, VIR_SNIC_VF_STATE_PROVISIONED);

    if (qemuSnicDetachInterface(driver, net) < 0) {
        ret = -1;
    }

    virDomainNetSetSnicVFState(net, VIR_SNIC_VF_STATE_ALLOCATED);

    return ret;
}
