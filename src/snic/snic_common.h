/*
 * snic_common.h: Common snic helper functions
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

#pragma once

#include "internal.h"
#include "virpci.h"
#include "virmacaddr.h"
#include "conf/virconftypes.h"
#include "snic_conf.h"

typedef struct _virSNICNetDefList virSNICNetDefList;
typedef virSNICNetDefList *virSNICNetDefListPtr;
struct _virSNICNetDefList {
    size_t naddrs;
    virPCIDeviceAddressPtr *addrs;
};

typedef struct _virSNICDiskDefList virSNICDiskDefList;
typedef virSNICDiskDefList *virSNICDiskDefListPtr;
struct _virSNICDiskDefList {
    size_t naddrs;
    virPCIDeviceAddressPtr *addrs;
};

void
virSNICNetDefListFree(virSNICNetDefListPtr list);

void
virSNICDiskDefListFree(virSNICDiskDefListPtr list);


typedef struct _virSNICNetDef virSNICNetDef;
typedef virSNICNetDef *virSNICNetDefPtr;
struct _virSNICNetDef {
    char port_uuid[VIR_UUID_STRING_BUFLEN];
    char *port_name;
    char macaddr[VIR_MAC_STRING_BUFLEN];

    uint32_t queue_num;
    uint32_t queue_size;
    uint32_t mtu;
    uint32_t vlan_id;
    virPCIDeviceAddress vf_addr;

    size_t num_enabled_features;
    char *enabled_features[64];

    size_t num_disabled_features;
    char *disabled_features[64];
};


typedef struct _virSNICDiskDef virSNICDiskDef;
typedef virSNICDiskDef *virSNICDiskDefPtr;
struct _virSNICDiskDef {
    char attachmentid[VIR_UUID_STRING_BUFLEN];
    char *pool_name;
    char *rbd_name;
    bool encrypted;
    char *driver_volume_type;
    char secret_uuid[VIR_UUID_STRING_BUFLEN];
    bool bootable;

    uint32_t queue_num;
    uint32_t queue_size;
    virPCIDeviceAddress vf_addr;

    size_t num_enabled_features;
    char *enabled_features[64];

    size_t num_disabled_features;
    char *disabled_features[64];
};


void
virSNICNetDefFree(virSNICNetDefPtr def);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(virSNICNetDef,
                              virSNICNetDefFree);

void
virSNICDiskDefFree(virSNICDiskDefPtr def);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(virSNICDiskDef,
                              virSNICDiskDefFree);


typedef struct _virSNICDevStats virSNICDevStats;
typedef virSNICDevStats *virSNICDevStatsPtr;
struct _virSNICDevStats {
    virSnicDeviceTyper dev_type;
    virPCIDeviceAddress vf_addr;
    uint32_t queue_num;
};


typedef struct _virSNICDevStatsList virSNICDevStatsList;
typedef virSNICDevStatsList *virSNICDevStatsListPtr;
struct _virSNICDevStatsList {
    size_t ndevs;
    virSNICDevStatsPtr *devs;
};

void
virSNICDevStatsListFree(virSNICDevStatsListPtr statslist);
G_DEFINE_AUTOPTR_CLEANUP_FUNC(virSNICDevStatsList,
                              virSNICDevStatsListFree);

virSNICNetDefPtr
virSNICCreateSNICNetDef(virDomainNetDefPtr net);

virSNICDiskDefPtr
virSNICCreateSNICDiskDef(virDomainDiskDefPtr disk);
