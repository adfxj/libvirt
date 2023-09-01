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

#define SNIC_RPC_SYNC_VF_NONE  0x0
#define SNIC_RPC_SYNC_VF_NET   0x1
#define SNIC_RPC_SYNC_VF_BLK   0x2
#define SNIC_RPC_SYNC_VF_ALL   0x3
#define SNIC_RPC_SYNC_VF_MASK  0x3

#define SNIC_MAX_VFS            512

#define SNIC_DISK_ID_BYTES 20  /* ID string length */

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

    char *unix_path;
};


typedef struct _virSNICDiskDef virSNICDiskDef;
typedef virSNICDiskDef *virSNICDiskDefPtr;
struct _virSNICDiskDef {
    char attachmentid[VIR_UUID_STRING_BUFLEN];
    char serial[SNIC_DISK_ID_BYTES + 1];
    char *pool_name;
    char *rbd_name;
    char cluster_uuid[VIR_UUID_STRING_BUFLEN];

    uint32_t queue_num;
    uint32_t queue_size;
    virPCIDeviceAddress vf_addr;

    size_t num_enabled_features;
    char *enabled_features[64];

    size_t num_disabled_features;
    char *disabled_features[64];

    char *unix_path;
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
    int status;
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

typedef struct _virSNICDevQueryItem virSNICDevQueryItem;
typedef virSNICDevQueryItem *virSNICDevQueryItemPtr;
struct _virSNICDevQueryItem {
    virSnicDeviceTyper dev_type;
    virPCIDeviceAddress vf_addr;
    char uuid[VIR_UUID_STRING_BUFLEN];
    char *unix_path;
    int status; // 0: normal; 1: abnormal;
    bool inuse;
};

void
virSNICDevQueryItemFree(virSNICDevQueryItemPtr item);

typedef struct _virSNICDevQueryList virSNICDevQueryList;
typedef virSNICDevQueryList *virSNICDevQueryListPtr;
struct _virSNICDevQueryList {
    size_t nitems;
    virSNICDevQueryItemPtr *items;
};

void
virSNICDevQueryListFree(virSNICDevQueryListPtr list);
G_DEFINE_AUTOPTR_CLEANUP_FUNC(virSNICDevQueryList,
                              virSNICDevQueryListFree);

char *virSNICMakeDanglingUUID(const char *orginalUuid);
