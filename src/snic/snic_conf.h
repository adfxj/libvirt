/*
 * snic_conf.h: snic conf header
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


#include "virenum.h"
#include "virpci.h"

typedef struct _virSnicRPCServerInfo virSnicRPCServerInfo;
typedef virSnicRPCServerInfo *virSnicRPCServerInfoPtr;
struct _virSnicRPCServerInfo {
    char*      ip;
    uint32_t   port;
    uint32_t   interval;        // heartbeat interval(s)
    uint32_t   countToDeath;    // heartbeat count to death
};


typedef enum {
    SNIC_DEVICE_TYPE_NET = 1 << 0,
    SNIC_DEVICE_TYPE_BLK = 1 << 1,

    SNIC_DEVICE_TYPE_LAST = 1 << 2
} virSnicDeviceTyper;


typedef struct _virSnicDeviceType virSnicDeviceType;
typedef virSnicDeviceType *virSnicDeviceTypePtr;
struct _virSnicDeviceType {
    uint32_t                 pf_num;
    char                    **pf_device_names;
    virPCIDeviceAddressPtr   pf_addrs;
    uint32_t                 vf_num_per_pf;
};


typedef struct _virSnicConf virSnicConf;
typedef virSnicConf *virSnicConfPtr;
struct _virSnicConf {
    virSnicRPCServerInfo     rpc_server;
    virSnicDeviceType        net;
    virSnicDeviceType        blk;
    uint32_t                 total_queues;
};


int virSnicConfigLoadBF2(void);
void virSnicConfDispose(void);
uint32_t virSnicGetTotalQueues(void);
virSnicRPCServerInfoPtr virSnicGetRPCServerInfo(void);
virSnicDeviceTypePtr virSnicGetDeviceType(virSnicDeviceTyper type);
