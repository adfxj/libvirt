/*
 * snic_agent.h: snic-agent header file
 *
 * Copyright (C) 2022 Guoyi Tu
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
 *
 */

#pragma once

#include "internal.h"
#include "virpci.h"
#include "virmacaddr.h"


typedef struct _virSNICUserNetworkAddress virSNICUserNetworkAddress;
typedef virSNICUserNetworkAddress *virSNICUserNetworkAddressPtr;
struct _virSNICUserNetworkAddress {
    int pf_id;
    int vf_id;
    virPCIDeviceAddress vf_bdf;
};

virSNICUserNetworkAddressPtr
virSNICUserNetworkAddressCopy(virSNICUserNetworkAddressPtr dst,
                              virSNICUserNetworkAddressPtr src);

void
virSNICUserNetworkAddressFree(virSNICUserNetworkAddressPtr addr);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(virSNICUserNetworkAddress,
                              virSNICUserNetworkAddressFree);


typedef struct _virSNICUserNetworkAddressList virSNICUserNetworkAddressList;
typedef virSNICUserNetworkAddressList *virSNICUserNetworkAddressListPtr;
struct _virSNICUserNetworkAddressList {
    size_t naddrs;
    virSNICUserNetworkAddressPtr *addrs;
};

void
virSNICUserNetworkAddressListFree(virSNICUserNetworkAddressListPtr list);


typedef struct _virSNICUserNetworkConfig virSNICUserNetworkConfig;
typedef virSNICUserNetworkConfig *virSNICUserNetworkConfigPtr;
struct _virSNICUserNetworkConfig {
    char port_uuid[VIR_UUID_STRING_BUFLEN];
    char *port_name;
    char macaddr[VIR_MAC_STRING_BUFLEN];

    uint32_t queue_num;
    uint32_t queue_size;
    uint32_t mtu;
    uint32_t vlan_id;
    virSNICUserNetworkAddress vf_addr;

    size_t num_enabled_features;
    char *enabled_features[64];

    size_t num_disabled_features;
    char *disabled_features[64];
};


void
virSNICUserNetworkConfigFree(virSNICUserNetworkConfigPtr config);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(virSNICUserNetworkConfig,
                              virSNICUserNetworkConfigFree);


typedef struct _virSNICPhysicalFunction virSNICPhysicalFunction;
typedef virSNICPhysicalFunction *virSNICPhysicalFunctionPtr;
struct _virSNICPhysicalFunction {
    virPCIDeviceAddress bdf;
    char *type;
    int max_vfs;
    int avail_vfs;
    size_t num_supported_features;
    char *supported_features[64];
};

void
virSNICPhysicalFunctionFree(virSNICPhysicalFunctionPtr pf);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(virSNICPhysicalFunction,
                              virSNICPhysicalFunctionFree);


typedef struct _virSNICHardwareInfo virSNICHardwareInfo;
typedef virSNICHardwareInfo *virSNICHardwareInfoPtr;
struct _virSNICHardwareInfo {
    int max_queues;
    int avail_queues;
    virSNICPhysicalFunctionPtr *pfs;
    size_t npfs;
};

void
virSNICHardwareInfoFree(virSNICHardwareInfoPtr info);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(virSNICHardwareInfo, virSNICHardwareInfoFree);

void
SnicAgentInit(const char *ip, uint16_t port);

void
SnicAgentDeinit(void);

virSNICUserNetworkAddressPtr
SnicAgentAttachUserNetwork(virSNICUserNetworkConfigPtr config);
int
SnicAgentDetachUserNetwork(const char *port_uuid,
                           const char *port_name,
                           const char *mac);

virSNICHardwareInfoPtr
SnicAgentCollectHardwareVirt(void);
