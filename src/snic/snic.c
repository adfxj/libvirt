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

static struct snicDriver *oldDrivers[] = {
    &snicDriverBF2,
    NULL
};

#define MAX_SNIC_DRIVERS 8
typedef struct virSnicDriverInfo
{
    struct snicDriver *driver;
    struct virSnicStateDriver *stateDriver;
    bool active;
} virSnicDriverInfo;

static virSnicDriverInfo drivers[MAX_SNIC_DRIVERS];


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


int
virSnicLoadDrivers(void)
{
    /*
     * Call the register function of snic driver here
     */
    virSnicBF2RegisterDriver();
    return 0;
}


int
virSnicRegisterDriver(struct snicDriver* driver, struct virSnicStateDriver *stateDriver)
{
    int i;

    for (i = 0; i < MAX_SNIC_DRIVERS; i++) {
        if (!drivers[i].driver) {
            break;
        }
    }
    if (i == MAX_SNIC_DRIVERS) {
        VIR_WARN("There are too much snic drivers to register");
        return -1;
    }
    drivers[i].driver = driver;
    drivers[i].stateDriver = stateDriver;
    return 0;
}


static struct snicDriver *
virSnicGetDriver(const char *name)
{
    int i;

    for (i = 0; i < MAX_SNIC_DRIVERS; i++) {
        if (!drivers[i].driver) {
            break;
        }
        if (strcmp(drivers[i].driver->name, name) == 0) {
            if (drivers[i].active) {
                return drivers[i].driver;
            } else {
                virReportError(VIR_ERR_INTERNAL_ERROR,
                               _("The %s snic driver state is invalid, "
                                 "please fix it up first"), name);
                return NULL;
            }
        }
    }
    virReportError(VIR_ERR_INTERNAL_ERROR, _("No available snic driver"));
    return NULL;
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
    struct snicDriver **drv = oldDrivers;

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


bool
virSnicSupportType(virSnicType type)
{
    int i;

    for (i = 0; i < MAX_SNIC_DRIVERS; i++) {
        if (!drivers[i].driver) {
            break;
        }
        if (type == VIR_SNIC_TYPE_DPU &&
            strcmp(drivers[i].driver->name, SNIC_DRIVER_BF2_NAME) == 0) {
            return true;

        }
    }
    return false;
}


int
virSnicInitialize(virQEMUDriverPtr qemu_driver)
{
    int i = 0;

    for (i = 0; i < MAX_SNIC_DRIVERS; i++) {
        if (!drivers[i].driver) {
            break;
        }
        if (drivers[i].stateDriver->stateInitialize(qemu_driver) == 0) {
            drivers[i].active = true;
        }
    }
    return 0;
}


int
virSnicCleanup(void)
{
    int i = 0;

    for (i = 0; i < MAX_SNIC_DRIVERS; i++) {
        if (!drivers[i].driver) {
            break;
        }
        if (drivers[i].active) {
            drivers[i].stateDriver->stateCleanup();
        }
    }
    return 0;
}


/**
 * virSnicGetXMLDesc:
 *
 * Get Snic XML description on current host.
 *
 * Returns snic resource description xml.
 */
char*
virSnicGetXMLDesc(void)
{
    const char *defaultName = SNIC_DRIVER_BF2_NAME;
    struct snicDriver *driver;

    driver = virSnicGetDriver(defaultName);
    if (!driver) {
        return NULL;
    }

    if (!driver->xmldesc) {
        return NULL;
    }

    return driver->xmldesc();
}


int
virSnicInterfaceAttach(virDomainDefPtr def, virDomainNetDefPtr net)
{
    const char *defaultName = SNIC_DRIVER_BF2_NAME;
    struct snicDriver *driver;

    driver = virSnicGetDriver(defaultName);
    if (!driver) {
        return -1;
    }

    if (!driver->interfaceAttach) {
        return -1;
    }
    return driver->interfaceAttach(def, net);
}

int
virSnicInterfaceDetach(virDomainDefPtr def, virDomainNetDefPtr net)
{
    const char *defaultName = SNIC_DRIVER_BF2_NAME;
    struct snicDriver *driver;

    driver = virSnicGetDriver(defaultName);
    if (!driver) {
        return -1;
    }

    if (!driver->interfaceDetach) {
        return -1;
    }
    return driver->interfaceDetach(def, net);
}


int
virSnicStorageAttach(const virDomainDefPtr def, virDomainDiskDefPtr disk)
{
    const char *defaultName = SNIC_DRIVER_BF2_NAME;
    struct snicDriver *driver;

    driver = virSnicGetDriver(defaultName);
    if (!driver) {
        return -1;
    }

    if (!driver->storageAttach) {
        return -1;
    }
    return driver->storageAttach(def, disk);
}


int
virSnicStorageDetach(virDomainDefPtr def, virDomainDiskDefPtr disk)
{
    const char *defaultName = SNIC_DRIVER_BF2_NAME;
    struct snicDriver *driver;

    driver = virSnicGetDriver(defaultName);
    if (!driver) {
        return -1;
    }

    if (!driver->storageDetach) {
        return -1;
    }
    return driver->storageDetach(def, disk);
}


/**
 * virSnicStorageVolume
 *
 * resize a volume
 *
 * Returns 0 on success. -1 on error
 */
int
virSnicStorageResize(const virDomainDefPtr def,
                     virDomainDiskDefPtr disk,
                     unsigned long long new_size)
{
    const char *defaultName = SNIC_DRIVER_BF2_NAME;
    struct snicDriver *driver;

    driver = virSnicGetDriver(defaultName);
    if (!driver) {
        return -1;
    }

    if (!driver->storageResize) {
        return -1;
    }
    return driver->storageResize(def, disk, new_size);
}

