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
    if (!virSnicProbe()) {
        return NULL;
    }

    return drv_plugged->xmldesc(drv_plugged);
}
