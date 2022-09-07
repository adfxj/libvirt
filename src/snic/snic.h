/*
 * snic.h: functions for snic manipulation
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

#include "virerror.h"
#include "datatypes.h"
#include "node_device_conf.h"
#include "qemu/qemu_conf.h"
#include "snic_agent.h"

typedef struct _virSnicPFData virSnicPFData;
typedef virSnicPFData *virSnicPFDataPtr;
struct _virSnicPFData {
    uint32_t id;
    uint32_t type;
    uint32_t domain;
    uint32_t bus;
    uint32_t slot;
    uint32_t function;

    size_t num_virtual_functions;
    virPCIDeviceAddressPtr *virtual_functions;
    bool *virtual_functions_used; /* virtual_functions_used[i] indicate virtual_functions[i] is in use */
};

void virSnicPFDataFree(virSnicPFDataPtr pfdata);


struct snicDriver;
typedef struct _virSnicData virSnicData;
typedef virSnicData *virSnicDataPtr;
struct _virSnicData {
    uint32_t  numa;
    uint32_t  queue_max;
    uint32_t  queue_avail;
    size_t  num_pfs;
    virSnicPFDataPtr *pfs;
};

void virSnicDataFree(virSnicDataPtr snicData);
G_DEFINE_AUTOPTR_CLEANUP_FUNC(virSnicData, virSnicDataFree);

typedef int
(*virSnicProbeCB)(struct snicDriver *drv);

typedef int
(*virSnicInitializeCB)(virQEMUDriverPtr qemu_driver);

typedef int
(*virSnicCleanupCB)(void);

typedef char *
(*virSnicGetXMLDescCB)(virSNICUserNetworkAddressListPtr attachedDevices);

typedef virPCIDeviceAddressPtr
(*virSnicGetAvailNetworkVFCB)(virSNICUserNetworkAddressListPtr attachedDevices);

typedef bool
(*virSnicVFExistCB)(virPCIDeviceAddressPtr pciAddr);

typedef int
(*virSnicAddVdpaVfCB)(struct snicDriver *drv, const char *path, const char *bdf);

typedef int
(*virSnicDelVdpaVfCB)(struct snicDriver *drv, const char *path, const char *bdf);

typedef int
(*virSnicAttachUserNetworkCB)(virSNICUserNetworkConfigPtr config);

typedef int
(*virSnicDetachUserNetworkCB)(const char *port_uuid,
                              const char *port_name,
                              const char *mac);

struct snicDriver {
    const char *name;
    virSnicProbeCB           probe;
    virSnicInitializeCB     initialize;
    virSnicCleanupCB        cleanup;
    virSnicGetXMLDescCB      xmldesc;
    virSnicGetAvailNetworkVFCB  getAvailNetworkVF;
    virSnicVFExistCB            vfExist;
    virSnicAddVdpaVfCB       addvdpavf;
    virSnicDelVdpaVfCB       delvdpavf;
    virSnicAttachUserNetworkCB attachUserNetwork;
    virSnicDetachUserNetworkCB detachUserNetwork;
};

const char*
virSnicProbe(void) G_GNUC_NO_INLINE;

int
virSnicInitialize(virQEMUDriverPtr qemu_driver) G_GNUC_NO_INLINE;

int
virSnicCleanup(void) G_GNUC_NO_INLINE;

char*
virSnicGetXMLDesc(virSNICUserNetworkAddressListPtr attachedDevices) G_GNUC_NO_INLINE;

virPCIDeviceAddressPtr
virSnicGetAvailNetworkVF(virSNICUserNetworkAddressListPtr attachedDevices);

bool
virSnicVFExist(virPCIDeviceAddressPtr pciAddr);

int
virSnicAddVdpaVf(const char *path, const char *bdf) G_GNUC_NO_INLINE;

int
virSnicDelVdpaVf(const char *path, const char *bdf) G_GNUC_NO_INLINE;

int
virSnicAttachUserNetwork(virSNICUserNetworkConfigPtr config) G_GNUC_NO_INLINE;

int
virSnicDetachUserNetwork(const char *port_uuid,
                         const char *port_name,
                         const char *mac) G_GNUC_NO_INLINE;
