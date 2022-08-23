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

#define VIR_FROM_THIS VIR_FROM_QEMU

VIR_LOG_INIT("qemu.qemu_snic");


static void
qemuSnicSetInterfaceFeature(virSNICUserNetworkConfigPtr config,
                            const char *feature,
                            const virTristateSwitch value)
{
    if (value == VIR_TRISTATE_SWITCH_ON) {
        config->enabled_features[config->num_enabled_features] = g_strdup(feature);
        config->num_enabled_features++;
    } else if (value == VIR_TRISTATE_SWITCH_OFF) {
        config->disabled_features[config->num_disabled_features] = g_strdup(feature);
        config->num_disabled_features++;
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
qemuSnicAttachInterface(virQEMUDriverPtr driver,
                        virDomainNetDefPtr net)
{
    virPCIDeviceAddressPtr addr = NULL;
    virSNICUserNetworkAddressListPtr attachedDevices = NULL;
    virSNICUserNetworkConfigPtr config = NULL;
    g_autoptr(virSNICUserNetworkAddress) retAddr = NULL;
    char *bdfstr = NULL;

    if (net->data.snic.addr) {
        if (!virSnicVFExist(&(net->data.snic.addr->vf_bdf))) {
            bdfstr = virPCIDeviceAddressAsString(&(net->data.snic.addr->vf_bdf));
            VIR_WARN(_("SNIC VF '%s' not found"), bdfstr);
            VIR_FREE(bdfstr);
            virSNICUserNetworkAddressFree(net->data.snic.addr);
            net->data.snic.addr = NULL;
        }
    }

    if (!net->data.snic.addr) {
        attachedDevices = virDomainObjListGetAttachedSNICDevices(driver->domains);
        addr = virSnicGetAvailNetworkVF(attachedDevices);
        virSNICUserNetworkAddressListFree(attachedDevices);
        if (!addr) {
            virReportError(VIR_ERR_INTERNAL_ERROR,
                                   _("No available SNIC VF found"));
            return -1;
        }
        net->data.snic.addr = g_new0(virSNICUserNetworkAddress, 1);
        virPCIDeviceAddressCopy(&(net->data.snic.addr->vf_bdf), addr);

        /*
         * FIXME: Find pf_id/vf_id by execute mst tool
         */
        net->data.snic.addr->pf_id = -1;
        net->data.snic.addr->vf_id = -1;
        virPCIDeviceAddressFree(addr);
    }

    config = g_new0(virSNICUserNetworkConfig, 1);
    virUUIDFormat(net->data.snic.uuid, config->port_uuid);

    bdfstr = virPCIDeviceAddressAsString(&(net->data.snic.addr->vf_bdf));
    VIR_INFO(_("Allocate SNIC VF %s for port_uuid %s"), bdfstr, config->port_uuid);
    VIR_FREE(bdfstr);

    /*
     * FIXME: Generate port name
     */
    config->port_name = g_strdup(config->port_uuid);
    virMacAddrFormat(&net->mac, config->macaddr);

    config->queue_num = net->driver.virtio.queues;
    config->queue_size = net->driver.virtio.tx_queue_size > net->driver.virtio.rx_queue_size ?
            net->driver.virtio.tx_queue_size : net->driver.virtio.rx_queue_size;

    config->mtu = net->mtu;
    if (net->vlan.nTags > 0) {
        config->vlan_id = net->vlan.tag[0];
    }

    config->vf_addr.pf_id = net->data.snic.addr->pf_id;
    config->vf_addr.vf_id = net->data.snic.addr->vf_id;
    virPCIDeviceAddressCopy(&(config->vf_addr.vf_bdf), &(net->data.snic.addr->vf_bdf));


    qemuSnicSetInterfaceFeature(config, "csum", net->driver.virtio.host.csum);
    qemuSnicSetInterfaceFeature(config, "gso", net->driver.virtio.host.gso);
    qemuSnicSetInterfaceFeature(config, "host_tso4", net->driver.virtio.host.tso4);
    qemuSnicSetInterfaceFeature(config, "host_tso6", net->driver.virtio.host.tso6);
    qemuSnicSetInterfaceFeature(config, "host_ecn", net->driver.virtio.host.ecn);
    qemuSnicSetInterfaceFeature(config, "host_ufo", net->driver.virtio.host.ufo);
    qemuSnicSetInterfaceFeature(config, "mrg_rxbuf", net->driver.virtio.host.mrg_rxbuf);

    qemuSnicSetInterfaceFeature(config, "guest_csum", net->driver.virtio.guest.csum);
    qemuSnicSetInterfaceFeature(config, "guest_tso4", net->driver.virtio.guest.tso4);
    qemuSnicSetInterfaceFeature(config, "guest_tso6", net->driver.virtio.guest.tso6);
    qemuSnicSetInterfaceFeature(config, "guest_ecn", net->driver.virtio.guest.ecn);
    qemuSnicSetInterfaceFeature(config, "guest_ufo", net->driver.virtio.guest.ufo);

    retAddr = virSnicAttachUserNetwork(config);
    if (!retAddr) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       _("Failed to attach vf for port_uuid %s"), config->port_uuid);
        return -1;
    }
    return 0;
}


int
qemuSnicStartInterface(virQEMUDriverPtr driver,
                        virDomainNetDefPtr net)
{
    int ret;
    g_autofree char *bdfstr = NULL;

    if (qemuSnicAttachInterface(driver, net) < 0) {
        return -1;
    }

    bdfstr = virPCIDeviceAddressAsString(&(net->data.snic.addr->vf_bdf));
    ret = virSnicAddVdpaVf(net->data.snic.vhu->data.nix.path, bdfstr);
    if (ret < 0) {
        char port_uuid[VIR_UUID_STRING_BUFLEN];
        virUUIDFormat(net->data.snic.uuid, port_uuid);
        if (qemuSnicDetachInterface(driver, net) < 0) {
            VIR_WARN(_("Failed to detach vf %s for port_uuid %s"), bdfstr, port_uuid);
        }
        return -1;
    }

    return 0;
}


int
qemuSnicDestroyInterface(virQEMUDriverPtr driver G_GNUC_UNUSED,
                         virDomainNetDefPtr net)
{
    g_autofree char *bdfstr = NULL;
    int ret = 0;

    if (qemuSnicDetachInterface(driver, net) < 0) {
        ret = -1;
    }

    bdfstr = virPCIDeviceAddressAsString(&(net->data.snic.addr->vf_bdf));
    if (virSnicDelVdpaVf(net->data.snic.vhu->data.nix.path, bdfstr) < 0) {
        VIR_ERROR(_("Failed to delete vdpa vf %s"), bdfstr);
        ret = -1;
    }
    return ret;
}
