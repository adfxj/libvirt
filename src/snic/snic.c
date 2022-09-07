/*
 * snic.c: functions for snic manipulation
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

#include "virlog.h"
#include "viralloc.h"
#include "virxml.h"
#include "snic.h"
#include "snic_bf2.h"
#include "capabilities.h"
#include "virstring.h"


#define VIR_FROM_THIS VIR_FROM_SNIC

VIR_LOG_INIT("snic.snic");

static struct snicDriver *drivers[] = {
    &snicDriverBF2,
    NULL
};

static struct snicDriver *drv_plugged;


void
virSnicPFDataFree(virSnicPFDataPtr pfdata)
{
    size_t i;

    if (!pfdata) {
        return;
    }

    for (i = 0; i < pfdata->num_virtual_functions; i++) {
        virPCIDeviceAddressFree(pfdata->virtual_functions[i]);
    }
    VIR_FREE(pfdata->virtual_functions);
    VIR_FREE(pfdata->virtual_functions_used);
    VIR_FREE(pfdata);
}


void
virSnicDataFree(virSnicDataPtr snicData)
{
    size_t i;

    if (!snicData) {
        return;
    }

    for (i = 0; i < snicData->num_pfs; i++) {
        virSnicPFDataFree(snicData->pfs[i]);
    }
    VIR_FREE(snicData->pfs);
    VIR_FREE(snicData);
}


/**
 * virSnicProbe:
 *
 * Probe Snic devices on current host.
 *
 * Returns plugged on snic name.
 */
const char*
virSnicProbe(void)
{
    struct snicDriver **drv = drivers;

    if (drv_plugged) {
        return drv_plugged->name;
    }

    while ((*drv)) {
        if ((*drv)->probe(*drv) == 0) {
            drv_plugged = *drv;
            return (*drv)->name;
        }
        drv++;
    }

    return NULL;
}


int
virSnicInitialize(virQEMUDriverPtr qemu_driver)
{
    if (!virSnicProbe()) {
        return -1;
    }

    if (!drv_plugged->initialize) {
        return 0;
    }
    return drv_plugged->initialize(qemu_driver);
}


int
virSnicCleanup(void)
{
    if (!drv_plugged || !drv_plugged->cleanup) {
        return 0;
    }
    return drv_plugged->cleanup();
}

/**
 * virSnicGetXMLDesc:
 *
 * Get Snic XML description on current host.
 *
 * Returns snic resource description xml.
 */
char*
virSnicGetXMLDesc(virSNICUserNetworkAddressListPtr attachedDevices)
{
    if (!virSnicProbe()) {
        return NULL;
    }

    return drv_plugged->xmldesc(attachedDevices);
}

/**
 * virSnicGetAvailNetworkVF:
 *
 * Get an available network vf
 *
 * Returns a pointer to virPCIDeviceAddress object on success.
 *         NULL on error
 */
virPCIDeviceAddressPtr
virSnicGetAvailNetworkVF(virSNICUserNetworkAddressListPtr attachedDevices)
{
    if (!virSnicProbe()) {
        return NULL;
    }

    if (!drv_plugged->getAvailNetworkVF) {
        return NULL;
    }
    return drv_plugged->getAvailNetworkVF(attachedDevices);
}


/**
 * virSnicVFExist:
 *
 * Check if Virtual Function exist.
 *
 * Returns true if exist
 */
bool
virSnicVFExist(virPCIDeviceAddressPtr pciAddr)
{
    if (!virSnicProbe()) {
        return false;
    }

    if (!drv_plugged->vfExist) {
        return false;
    }
    return drv_plugged->vfExist(pciAddr);
}


/**
 * virSnicAddVdpaVf:
 *
 * Add virtual function with specified pci addr to dpdk-vdpa, and
 * create unix socket with path.
 *
 * Returns 0 if ok.
 */
int
virSnicAddVdpaVf(const char *path, const char *bdf)
{
    if (!path || !bdf) {
        return -1;
    }

    if (!virSnicProbe()) {
        return -1;
    }

    return drv_plugged->addvdpavf(drv_plugged, path, bdf);
}


/**
 * virSnicDelVdpaVf:
 *
 * Remove virtual function with specified pci addr from dpdk-vdpa, and
 * destroy unix socket.
 *
 * Returns 0 if ok.
 */
int
virSnicDelVdpaVf(const char *path, const char *bdf)
{
    if (!path && !bdf) {
        return -1;
    }

    if (!virSnicProbe()) {
        return -1;
    }

    return drv_plugged->delvdpavf(drv_plugged, path, bdf);
}


/**
 * virSnicAttachUserNetwork
 *
 * Attach a user network from DPU hardware
 *
 * Returns 0 on success. -1 on error
 */
int
virSnicAttachUserNetwork(virSNICUserNetworkConfigPtr config)
{
    if (!virSnicProbe()) {
        return -1;
    }

    if (!drv_plugged->attachUserNetwork) {
        return -1;
    }
    return drv_plugged->attachUserNetwork(config);
}


/**
 * virSnicDetachUserNetwork
 *
 * Detach a user network from DPU
 *
 * Returns 0 on success;
 */
int
virSnicDetachUserNetwork(const char *port_uuid,
                         const char *port_name,
                         const char *mac)
{
    if (!virSnicProbe()) {
        return -1;
    }

    if (!drv_plugged->detachUserNetwork) {
        return -1;
    }
    return drv_plugged->detachUserNetwork(port_uuid, port_name, mac);
}
