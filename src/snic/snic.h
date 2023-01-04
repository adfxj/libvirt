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
#include "snic_vdpa.h"
#include "snic_common.h"

typedef struct _virSnicPFData virSnicPFData;
typedef virSnicPFData *virSnicPFDataPtr;
struct _virSnicPFData {
    uint32_t id;
    virSnicDeviceTyper type;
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
(*virSnicGetXMLDescCB)(void);

typedef int
(*virSnicAllocNetworkVFCB)(virDomainDefPtr def, virDomainNetDefPtr net);

typedef int
(*virSnicDeallocNetworkVFCB)(virDomainDefPtr def, virDomainNetDefPtr net);

typedef bool
(*virSnicNetVFExistCB)(virPCIDeviceAddressPtr pciAddr);

typedef int
(*virSnicAllocDiskVFCB)(const virDomainDef *def, virDomainDiskDefPtr disk);

typedef int
(*virSnicDeallocDiskVFCB)(const virDomainDef *def, virDomainDiskDefPtr disk);

typedef bool
(*virSnicDiskVFExistCB)(virPCIDeviceAddressPtr pciAddr);

typedef int
(*virSnicAddVdpaVfCB)(struct snicDriver *drv, const char *path, const char *bdf);

typedef int
(*virSnicDelVdpaVfCB)(struct snicDriver *drv, const char *path, const char *bdf);

typedef int
(*virSnicAttachUserNetworkCB)(virDomainDefPtr def, virDomainNetDefPtr net);

typedef int
(*virSnicDetachUserNetworkCB)(virDomainDefPtr def, virDomainNetDefPtr net);

typedef int
(*virSnicAttachVolumeCB)(const virDomainDefPtr def, virDomainDiskDefPtr disk);

typedef int
(*virSnicDetachVolumeCB)(const virDomainDefPtr def, virDomainDiskDefPtr disk);

typedef int
(*virSnicInterfaceAttachCB)(virDomainDefPtr def, virDomainNetDefPtr net);


typedef int
(*virSnicInterfaceDetachCB)(virDomainDefPtr def, virDomainNetDefPtr net);

typedef int
(*virSnicStorageAttachCB)(const virDomainDefPtr def, virDomainDiskDefPtr disk);

typedef int
(*virSnicStorageDetachCB)(virDomainDefPtr def, virDomainDiskDefPtr disk);

typedef int
(*virSnicStorageResizeCB)(const virDomainDefPtr def,
                          virDomainDiskDefPtr disk,
                          unsigned long long new_size);


struct snicDriver {
    const char *name;
    virSnicProbeCB             probe;
    virSnicInitializeCB        initialize;
    virSnicCleanupCB           cleanup;
    virSnicGetXMLDescCB        xmldesc;
    virSnicAllocNetworkVFCB    allocNetworkVF;
    virSnicDeallocNetworkVFCB  deallocNetworkVF;
    virSnicNetVFExistCB        netVFExist;
    virSnicAllocDiskVFCB       allocDiskVF;
    virSnicDeallocDiskVFCB     deallocDiskVF;
    virSnicDiskVFExistCB       diskVFExist;
    virSnicAddVdpaVfCB         addvdpavf;
    virSnicDelVdpaVfCB         delvdpavf;
    virSnicAttachUserNetworkCB attachUserNetwork;
    virSnicDetachUserNetworkCB detachUserNetwork;
    virSnicAttachVolumeCB      attachVolume;
    virSnicDetachVolumeCB      detachVolume;
    virSnicInterfaceAttachCB   interfaceAttach;
    virSnicInterfaceDetachCB   interfaceDetach;
    virSnicStorageAttachCB     storageAttach;
    virSnicStorageDetachCB     storageDetach;
    virSnicStorageResizeCB     storageResize;
};

const char*
virSnicProbe(void) G_GNUC_NO_INLINE;

int
virSnicInitialize(virQEMUDriverPtr qemu_driver) G_GNUC_NO_INLINE;

int
virSnicCleanup(void) G_GNUC_NO_INLINE;

char*
virSnicGetXMLDesc(void) G_GNUC_NO_INLINE;

int
virSnicAllocNetworkVF(virDomainDefPtr def, virDomainNetDefPtr net);

int
virSnicDeallocNetworkVF(virDomainDefPtr def, virDomainNetDefPtr net);

bool
virSnicNetVFExist(virPCIDeviceAddressPtr pciAddr);

int
virSnicAllocDiskVF(const virDomainDef *def, virDomainDiskDefPtr disk);

int
virSnicDeallocDiskVF(const virDomainDef *def, virDomainDiskDefPtr disk);

bool
virSnicDiskVFExist(virPCIDeviceAddressPtr pciAddr);

int
virSnicAddVdpaVf(const char *path, const char *bdf) G_GNUC_NO_INLINE;

int
virSnicDelVdpaVf(const char *path, const char *bdf) G_GNUC_NO_INLINE;

int
virSnicAttachUserNetwork(virDomainDefPtr def, virDomainNetDefPtr net) G_GNUC_NO_INLINE;

int
virSnicDetachUserNetwork(virDomainDefPtr def, virDomainNetDefPtr net) G_GNUC_NO_INLINE;

int
virSnicAttachVolume(const virDomainDefPtr def, virDomainDiskDefPtr disk) G_GNUC_NO_INLINE;

int
virSnicDetachVolume(const virDomainDefPtr def, virDomainDiskDefPtr disk) G_GNUC_NO_INLINE;


int
virSnicInterfaceAttach(virDomainDefPtr def, virDomainNetDefPtr net) G_GNUC_NO_INLINE;

int
virSnicInterfaceDetach(virDomainDefPtr def, virDomainNetDefPtr net) G_GNUC_NO_INLINE;

int
virSnicStorageAttach(const virDomainDefPtr def, virDomainDiskDefPtr disk) G_GNUC_NO_INLINE;

int
virSnicStorageDetach(virDomainDefPtr def, virDomainDiskDefPtr disk) G_GNUC_NO_INLINE;

int
virSnicStorageResize(const virDomainDefPtr def,
                     virDomainDiskDefPtr disk,
                     unsigned long long new_size) G_GNUC_NO_INLINE;
