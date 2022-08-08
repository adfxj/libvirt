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

typedef struct _virSNICUserNetworkConfig virSNICUserNetworkConfig;
typedef virSNICUserNetworkConfig *virSNICUserNetworkConfigPtr;
struct _virSNICUserNetworkConfig {
    char *port_uuid;
    char *port_name;
    char *mac;
    uint32_t queue_num;
    uint32_t queue_size;
    uint32_t mtu;

    size_t num_enabled_features;
    char *enabled_features[64];

    size_t num_disabled_features;
    char *disabled_features[64];
};


void
virSNICUserNetworkConfigFree(virSNICUserNetworkConfigPtr config);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(virSNICUserNetworkConfig,
                              virSNICUserNetworkConfigFree);


typedef struct _virSNICUserNetworkAddress virSNICUserNetworkAddress;
typedef virSNICUserNetworkAddress *virSNICUserNetworkAddressPtr;
struct _virSNICUserNetworkAddress {
    int pf_index;
    int vf_index;
    virPCIDeviceAddress vf_bdf;
};

void
virSNICUserNetworkAddressFree(virSNICUserNetworkAddressPtr addr);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(virSNICUserNetworkAddress,
                              virSNICUserNetworkAddressFree);


void
SnicAgentInit(const char *ip, uint16_t port);

void
SnicAgentDeinit(void);

virSNICUserNetworkAddressPtr
SnicAgentAttachUserNetwork(virSNICUserNetworkConfigPtr config);
int
SnicAgentDetachUserNetwork(const char *port_uuid);
