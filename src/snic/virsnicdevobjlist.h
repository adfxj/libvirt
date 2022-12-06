/*
 * virsnicdevobjlist.c: snic device list utilities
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
#include "snic_common.h"
#include "snic_conf.h"

typedef struct _virSnicDevObj virSnicDevObj;
typedef virSnicDevObj *virSnicDevObjPtr;
struct _virSnicDevObj {
    virObjectLockable parent;
    char domain_uuid[VIR_UUID_STRING_BUFLEN];
    virSnicDeviceTyper dev_type;
    union {
        virSNICNetDefPtr def;
        virSNICDiskDefPtr diskdef;
    } u;
};

typedef struct _virSnicDevObjList virSnicDevObjList;
typedef virSnicDevObjList *virSnicDevObjListPtr;

void
virSnicDevObjEndAPI(virSnicDevObjPtr *obj);

virSnicDevObjListPtr virSnicDevObjListNew(void);
void virSnicDevObjListFree(virSnicDevObjListPtr nets);
virSnicDevObjPtr
virSnicDevObjListLookupByUUID(virSnicDevObjListPtr nets,
                              const char *uuid);
virSnicDevObjPtr
virSnicDevObjListAssignNetDef(virSnicDevObjListPtr nets,
                              virSNICNetDefPtr def);
virSnicDevObjPtr
virSnicDevObjListUpdateNetDef(virSnicDevObjListPtr nets,
                              virSNICNetDefPtr def);
virSnicDevObjPtr
virSnicDevObjListAssignDiskDef(virSnicDevObjListPtr disks,
                               virSNICDiskDefPtr def);
virSnicDevObjPtr
virSnicDevObjListUpdateDiskDef(virSnicDevObjListPtr disks,
                               virSNICDiskDefPtr def);
virSnicDevObjPtr
virSnicDevObjListUpdateDiskDef(virSnicDevObjListPtr list,
                               virSNICDiskDefPtr def);
void
virSnicDevObjListRemove(virSnicDevObjListPtr nets,
                        virSnicDevObjPtr obj);

virSNICDevStatsListPtr
virSnicDevObjListGetDevStats(virSnicDevObjListPtr list);

typedef int (*virSnicDevObjListIterator)(virSnicDevObjPtr snicdev,
                                         void *opaque);

int virSnicDevObjListForEach(virSnicDevObjListPtr list,
                             virSnicDevObjListIterator callback,
                             void *opaque);
