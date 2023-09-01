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


typedef enum {
    VIR_SNIC_DEV_STATUS_NORMAL = 0,

    /* Abnormal state means that the VF is currently attached to vm,
     * but the state in vdpa/snic-agent is abnormal, need to be recovered
     * at the next synchronization phase */
    /* State abnormal in snic agent */
    VIR_SNIC_DEV_STATUS_AGENT_ABNORMAL = 0x01,
    /* State abnormal in vdpa */
    VIR_SNIC_DEV_STATUS_VDPA_ABNORMAL = 0x02,

    /* Dangling states means that the vf is not used by any vm,
     * but failed to removed from vdpa/snic-agent. */
    /* indicates that through the vf is not attached to any vm, we cannot delete it from snic-agent */
    VIR_SNIC_DEV_STATUS_AGENT_DANGLING = 0x04,
    /* indicates that through the vf is not attached to any vm, we cannot delete it from vdpa */
    VIR_SNIC_DEV_STATUS_VDPA_DANGLING = 0x08,
    VIR_SNIC_DEV_STATUS_DANGLING_MASK = VIR_SNIC_DEV_STATUS_AGENT_DANGLING | VIR_SNIC_DEV_STATUS_VDPA_DANGLING,

    VIR_SNIC_DEV_STATUS_LAST
} virSNICDevStatus;


typedef struct _virSnicDevObj virSnicDevObj;
typedef virSnicDevObj *virSnicDevObjPtr;
struct _virSnicDevObj {
    virObjectLockable parent;
    char *uuid;
    char domain_uuid[VIR_UUID_STRING_BUFLEN];
    virSnicDeviceTyper dev_type;
    virSNICDevStatus status;
    union {
        virSNICNetDefPtr def;
        virSNICDiskDefPtr diskdef;
    } u;
};

typedef struct _virSnicDevObjList virSnicDevObjList;
typedef virSnicDevObjList *virSnicDevObjListPtr;

virSNICDevStatus
virSnicDevSetDanglingStatus(virSnicDevObjPtr obj, virSNICDevStatus status);

bool virSnicDevObjIsDangling(virSnicDevObjPtr obj);

void
virSnicDevObjEndAPI(virSnicDevObjPtr *obj);

virSnicDevObjListPtr virSnicDevObjListNew(void);
void virSnicDevObjListFree(virSnicDevObjListPtr *list);
virSnicDevObjPtr
virSnicDevObjListLookupByUUID(virSnicDevObjListPtr list,
                              const char *uuid);
virSnicDevObjPtr
virSnicDevObjListAssignNetDef(virSnicDevObjListPtr nets,
                              const char *uuid,
                              virSNICNetDefPtr def);
virSnicDevObjPtr
virSnicDevObjListUpdateNetDef(virSnicDevObjListPtr nets,
                              const char *uuid,
                              virSNICNetDefPtr def);
virSnicDevObjPtr
virSnicDevObjListAssignDiskDef(virSnicDevObjListPtr disks,
                               const char *uuid,
                               virSNICDiskDefPtr def);
virSnicDevObjPtr
virSnicDevObjListUpdateDiskDef(virSnicDevObjListPtr list,
                               const char *uuid,
                               virSNICDiskDefPtr def);
int
virSnicDevObjListAdd(virSnicDevObjListPtr list,
                        const char *uuid,
                        virSnicDevObjPtr obj);
void
virSnicDevObjListRemove(virSnicDevObjListPtr list,
                        virSnicDevObjPtr obj);

virSNICDevStatsListPtr
virSnicDevObjListGetDevStats(virSnicDevObjListPtr list);

typedef int (*virSnicDevObjListIterator)(virSnicDevObjPtr snicdev,
                                         void *opaque);

int virSnicDevObjListForEach(virSnicDevObjListPtr list,
                             virSnicDevObjListIterator callback,
                             void *opaque);
