/*
 * snic_common.c: Common snic helper functions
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

#include "snic_common.h"
#include "virlog.h"
#include "viralloc.h"
#include "viruuid.h"
#include "qemu/qemu_conf.h"

#define VIR_FROM_THIS VIR_FROM_SNIC
VIR_LOG_INIT("snic.snic_common");

void
virSNICNetDefFree(virSNICNetDefPtr def)
{
    int i = 0;

    if (!def) {
        return;
    }

    VIR_FREE(def->port_name);
    VIR_FREE(def->unix_path);

    for (i = 0; i < def->num_enabled_features; i++) {
        VIR_FREE(def->enabled_features[i]);
    }

    for (i = 0; i < def->num_disabled_features; i++) {
        VIR_FREE(def->disabled_features[i]);
    }
    VIR_FREE(def);
}

void
virSNICDiskDefFree(virSNICDiskDefPtr def)
{
    int i = 0;

    if (!def) {
        return;
    }

    VIR_FREE(def->pool_name);
    VIR_FREE(def->rbd_name);
    VIR_FREE(def->unix_path);

    for (i = 0; i < def->num_enabled_features; i++) {
        VIR_FREE(def->enabled_features[i]);
    }

    for (i = 0; i < def->num_disabled_features; i++) {
        VIR_FREE(def->disabled_features[i]);
    }
    VIR_FREE(def);
}


void
virSNICNetDefListFree(virSNICNetDefListPtr list)
{
    size_t i;

    if (!list) {
        return;
    }

    for (i = 0; i < list->naddrs; i++) {
        virPCIDeviceAddressFree(list->addrs[i]);
    }

    VIR_FREE(list->addrs);
    VIR_FREE(list);
}


void
virSNICDiskDefListFree(virSNICDiskDefListPtr list)
{
    size_t i;

    if (!list) {
        return;
    }

    for (i = 0; i < list->naddrs; i++) {
        virPCIDeviceAddressFree(list->addrs[i]);
    }

    VIR_FREE(list->addrs);
    VIR_FREE(list);
}


static void
virSNICDevStatsFree(virSNICDevStatsPtr stats)
{
    VIR_FREE(stats);
}


void
virSNICDevStatsListFree(virSNICDevStatsListPtr statslist)
{
    size_t i;

    if (!statslist) {
        return;
    }

    for (i = 0; i < statslist->ndevs; i++) {
        virSNICDevStatsFree(statslist->devs[i]);
    }

    VIR_FREE(statslist->devs);
    VIR_FREE(statslist);

}


static void
virSNICSetNetFeature(virSNICNetDefPtr snicnet,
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

virSNICNetDefPtr
virSNICCreateSNICNetDef(virDomainNetDefPtr net)
{
    virSNICNetDefPtr snicnet = NULL;

    snicnet = g_new0(virSNICNetDef, 1);

    virUUIDFormat(net->data.snic.uuid, snicnet->port_uuid);
    snicnet->port_name = g_strdup(net->data.snic.port_name);
    virMacAddrFormat(&net->mac, snicnet->macaddr);

    snicnet->queue_num = net->driver.virtio.queues > 0 ? net->driver.virtio.queues : 1;
    snicnet->queue_size = net->driver.virtio.tx_queue_size > net->driver.virtio.rx_queue_size ?
            net->driver.virtio.tx_queue_size : net->driver.virtio.rx_queue_size;

    snicnet->mtu = net->mtu;
    if (net->vlan.nTags > 0) {
        snicnet->vlan_id = net->vlan.tag[0];
    }

    virPCIDeviceAddressCopy(&(snicnet->vf_addr), net->data.snic.vf_addr);

    virSNICSetNetFeature(snicnet, "csum", net->driver.virtio.host.csum);
    virSNICSetNetFeature(snicnet, "gso", net->driver.virtio.host.gso);
    virSNICSetNetFeature(snicnet, "host_tso4", net->driver.virtio.host.tso4);
    virSNICSetNetFeature(snicnet, "host_tso6", net->driver.virtio.host.tso6);
    virSNICSetNetFeature(snicnet, "host_ecn", net->driver.virtio.host.ecn);
    virSNICSetNetFeature(snicnet, "host_ufo", net->driver.virtio.host.ufo);
    virSNICSetNetFeature(snicnet, "mrg_rxbuf", net->driver.virtio.host.mrg_rxbuf);

    virSNICSetNetFeature(snicnet, "guest_csum", net->driver.virtio.guest.csum);
    virSNICSetNetFeature(snicnet, "guest_tso4", net->driver.virtio.guest.tso4);
    virSNICSetNetFeature(snicnet, "guest_tso6", net->driver.virtio.guest.tso6);
    virSNICSetNetFeature(snicnet, "guest_ecn", net->driver.virtio.guest.ecn);
    virSNICSetNetFeature(snicnet, "guest_ufo", net->driver.virtio.guest.ufo);

    snicnet->unix_path = g_strdup(net->data.snic.vhu->data.nix.path);
    return snicnet;
}

virSNICDiskDefPtr
virSNICCreateSNICDiskDef(virDomainDiskDefPtr disk)
{
    virSNICDiskDefPtr snicblk = NULL;
    virStorageSourceSNICDefPtr snic = disk->src->snic;

    snicblk = g_new0(virSNICDiskDef, 1);
    virUUIDFormat(snic->attachmentid, snicblk->attachmentid);

    g_snprintf(snicblk->serial, sizeof(snicblk->serial), "%s", disk->serial);
    snicblk->pool_name = g_strdup(snic->pool);
    snicblk->rbd_name = g_strdup(snic->volume);
    virUUIDFormat(snic->clusterid, snicblk->cluster_uuid);

    snicblk->queue_num = disk->queues;
    snicblk->queue_size = disk->queue_size;

    virPCIDeviceAddressCopy(&(snicblk->vf_addr), snic->vf_addr);

    snicblk->unix_path = g_strdup(disk->src->vhostuser->data.nix.path);

    return snicblk;
}


void
virSNICDevQueryItemFree(virSNICDevQueryItemPtr item)
{
    if (!item) {
        return;
    }

    VIR_FREE(item->unix_path);
    VIR_FREE(item);
}


void
virSNICDevQueryListFree(virSNICDevQueryListPtr list)
{
    size_t i;

    if (!list) {
        return;
    }

    for (i = 0; i < list->nitems; i++) {
        virSNICDevQueryItemFree(list->items[i]);
    }

    VIR_FREE(list->items);
    VIR_FREE(list);
}


char *virSNICMakeDanglingUUID(const char *orginalUuid)
{
    size_t len = VIR_UUID_STRING_BUFLEN + 16;
    char *uuid;

    uuid = g_malloc0(len);
    g_snprintf(uuid, len, "%s-dangling", orginalUuid);
    return uuid;
}
