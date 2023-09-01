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

#include <config.h>

#include "virsnicdevobjlist.h"
#include "virobject.h"
#include "virlog.h"
#include "viralloc.h"
#include "viruuid.h"
#include "virhash.h"

#define VIR_FROM_THIS VIR_FROM_SNIC
VIR_LOG_INIT("snic.snicdevobjlist");


struct _virSnicDevObjList {
    virObjectRWLockable parent;

    /* name string -> virSnicDevObj mapping
     * for O(1), lockless lookup-by-name */
    virHashTable *objs;

};


static virClassPtr virSnicDevObjClass;
static virClassPtr virSnicDevObjListClass;
static void virSnicDevObjDispose(void *opaque);
static void virSnicDevObjListDispose(void *obj);


static int
virSnicDevObjOnceInit(void)
{
    if (!VIR_CLASS_NEW(virSnicDevObj, virClassForObjectLockable()))
        return -1;

    return 0;
}

VIR_ONCE_GLOBAL_INIT(virSnicDevObj);


static void
virSnicDevObjDispose(void *opaque)
{
    virSnicDevObjPtr obj = opaque;

    VIR_FREE(obj->uuid);
    if (obj->dev_type == SNIC_DEVICE_TYPE_NET) {
        virSNICNetDefFree(obj->u.def);
    } else if (obj->dev_type == SNIC_DEVICE_TYPE_BLK) {
        virSNICDiskDefFree(obj->u.diskdef);
    }
}


static  virSnicDevObjPtr
virSnicDetObjNew(void)
{
    virSnicDevObjPtr obj;

    if (virSnicDevObjInitialize() < 0)
        return NULL;

    if (!(obj = virObjectLockableNew(virSnicDevObjClass)))
        return NULL;

    virObjectLock(obj);
    return obj;
}


virSNICDevStatus
virSnicDevSetDanglingStatus(virSnicDevObjPtr obj, virSNICDevStatus status)
{
    obj->status &= VIR_SNIC_DEV_STATUS_DANGLING_MASK;
    obj->status |= status;
    return obj->status;
}


bool virSnicDevObjIsDangling(virSnicDevObjPtr obj)
{
    return obj->status & VIR_SNIC_DEV_STATUS_DANGLING_MASK;
}


void
virSnicDevObjEndAPI(virSnicDevObjPtr *obj)
{
    if (!*obj)
        return;

    virObjectUnlock(*obj);
    virObjectUnref(*obj);
    *obj = NULL;
}



static int virSnicDevObjListOnceInit(void)
{
    if (!VIR_CLASS_NEW(virSnicDevObjList, virClassForObjectRWLockable()))
        return -1;

    return 0;
}

VIR_ONCE_GLOBAL_INIT(virSnicDevObjList);

virSnicDevObjListPtr
virSnicDevObjListNew(void)
{
    virSnicDevObjListPtr list;

    if (virSnicDevObjListInitialize() < 0)
        return NULL;

    if (!(list = virObjectRWLockableNew(virSnicDevObjListClass)))
        return NULL;

    if (!(list->objs = virHashNew(virObjectFreeHashData))) {
        virObjectUnref(list);
        return NULL;
    }

    return list;
}


static void
virSnicDevObjListDispose(void *obj)
{
    virSnicDevObjListPtr list = obj;

    virObjectRWLockWrite(list);
    virHashFree(list->objs);
    list->objs = NULL;
    virObjectRWUnlock(list);
}


void
virSnicDevObjListFree(virSnicDevObjListPtr *list)
{
    virObjectUnref(*list);
    *list = NULL;
}


static int
virSnicDevObjListAddLocked(virSnicDevObjListPtr list,
                           const char *name,
                           virSnicDevObjPtr obj)
{

    if (virHashAddEntry(list->objs, name, obj) < 0) {
        return -1;
    }
    virObjectRef(obj);
    return 0;
}


virSnicDevObjPtr
virSnicDevObjListAssignNetDef(virSnicDevObjListPtr list,
                              const char *uuid,
                              virSNICNetDefPtr def)
{
    virSnicDevObjPtr obj = NULL;

    if (!list || !list->objs)
        return NULL;

    virObjectRWLockWrite(list);
    if (virHashLookup(list->objs, uuid) != NULL) {
        virReportError(VIR_ERR_OPERATION_FAILED,
                       _("snic net object %s already exists"),
                       uuid);
        goto cleanup;
    }

    if (!(obj = virSnicDetObjNew())) {
        goto cleanup;
    }

    if (virSnicDevObjListAddLocked(list, uuid, obj) < 0) {
        virSnicDevObjEndAPI(&obj);
        goto cleanup;
    }
    obj->uuid = g_strdup(uuid);
    obj->u.def = def;
    obj->dev_type = SNIC_DEVICE_TYPE_NET;
cleanup:
    virObjectRWUnlock(list);
    return obj;
}


virSnicDevObjPtr
virSnicDevObjListAssignDiskDef(virSnicDevObjListPtr list,
                               const char *uuid,
                               virSNICDiskDefPtr def)
{
    virSnicDevObjPtr obj = NULL;

    if (!list || !list->objs)
        return NULL;

    virObjectRWLockWrite(list);
    if (virHashLookup(list->objs, uuid) != NULL) {
        virReportError(VIR_ERR_OPERATION_FAILED,
                       _("snic blk object %s already exists"),
                       uuid);
        goto cleanup;
    }

    if (!(obj = virSnicDetObjNew())) {
        goto cleanup;
    }

    if (virSnicDevObjListAddLocked(list, uuid, obj) < 0) {
        virSnicDevObjEndAPI(&obj);
        goto cleanup;
    }
    obj->uuid = g_strdup(uuid);
    obj->u.diskdef = def;
    obj->dev_type = SNIC_DEVICE_TYPE_BLK;
cleanup:
    virObjectRWUnlock(list);
    return obj;
}


static virSnicDevObjPtr
virSnicDevObjListLookupByUUIDLocked(virSnicDevObjListPtr list,
                                    const char *uuid)
{
    virSnicDevObjPtr obj = NULL;

    obj = virHashLookup(list->objs, uuid);
    if (!obj) {
        return NULL;
    }

    virObjectRef(obj);
    virObjectLock(obj);
    return obj;
}


virSnicDevObjPtr
virSnicDevObjListLookupByUUID(virSnicDevObjListPtr list,
                              const char *uuid)
{
    virSnicDevObjPtr net = NULL;

    if (!list || !list->objs)
        return NULL;

    virObjectRWLockWrite(list);
    net = virSnicDevObjListLookupByUUIDLocked(list, uuid);
    virObjectRWUnlock(list);
    return net;
}


virSnicDevObjPtr
virSnicDevObjListUpdateNetDef(virSnicDevObjListPtr list,
                              const char *uuid,
                              virSNICNetDefPtr def)
{
    virSnicDevObjPtr obj = NULL;

    if (!list || !list->objs)
        return NULL;

    virObjectRWLockWrite(list);
    obj = virSnicDevObjListLookupByUUIDLocked(list, uuid);
    if (!obj) {
        virReportError(VIR_ERR_OPERATION_FAILED,
                       _("snic net object %s doesn't exists"),
                       uuid);
        goto cleanup;
    }

    virSNICNetDefFree(obj->u.def);
    obj->u.def = def;
cleanup:
    virObjectRWUnlock(list);
    return obj;
}


virSnicDevObjPtr
virSnicDevObjListUpdateDiskDef(virSnicDevObjListPtr list,
                               const char *uuid,
                               virSNICDiskDefPtr def)
{
    virSnicDevObjPtr obj = NULL;

    if (!list || !list->objs)
        return NULL;

    virObjectRWLockWrite(list);
    obj = virSnicDevObjListLookupByUUIDLocked(list, uuid);
    if (!obj) {
        virReportError(VIR_ERR_OPERATION_FAILED,
                       _("snic disk object %s doesn't exists"),
                       uuid);
        goto cleanup;
    }

    virSNICDiskDefFree(obj->u.diskdef);
    obj->u.diskdef = def;
cleanup:
    virObjectRWUnlock(list);
    return obj;
}


int
virSnicDevObjListAdd(virSnicDevObjListPtr list,
                        const char *uuid,
                        virSnicDevObjPtr obj)
{
    int ret = -1;

    if (!list || !list->objs)
        return -1;

    virObjectRWLockWrite(list);
    if (virHashLookup(list->objs, uuid) != NULL) {
        virReportError(VIR_ERR_OPERATION_FAILED,
                       _("snic dev object %s already exists"),
                       uuid);
        goto cleanup;
    }

    if (virSnicDevObjListAddLocked(list, uuid, obj) < 0) {
        goto cleanup;
    }
    VIR_FREE(obj->uuid);
    obj->uuid = g_strdup(uuid);
    ret = 0;
cleanup:
    virObjectRWUnlock(list);
    return ret;
}


void
virSnicDevObjListRemove(virSnicDevObjListPtr list,
                        virSnicDevObjPtr obj)
{
    if (!list || !list->objs)
        return;

    virObjectRef(obj);
    virObjectUnlock(obj);
    virObjectRWLockWrite(list);
    virObjectLock(obj);
    virHashRemoveEntry(list->objs, obj->uuid);
    virObjectUnlock(obj);
    virObjectUnref(obj);
    virObjectRWUnlock(list);
}


static int
virSnicDevObjListGetStatCallback(void *payload,
                                 const char *name G_GNUC_UNUSED,
                                 void *opaque)
{
    virSnicDevObjPtr obj = payload;
    virSNICDevStatsListPtr statslist = opaque;
    virSNICDevStatsPtr stats = NULL;

    stats = g_new0(virSNICDevStats, 1);
    stats->dev_type = obj->dev_type;
    stats->status = obj->status;
    if (obj->dev_type == SNIC_DEVICE_TYPE_NET) {
        virPCIDeviceAddressCopy(&stats->vf_addr,
                                &(obj->u.def->vf_addr));
        stats->queue_num = 4;
        if (obj->u.def->queue_num)
            stats->queue_num = 2 * obj->u.def->queue_num + 2;
    } else if (obj->dev_type == SNIC_DEVICE_TYPE_BLK) {
        virPCIDeviceAddressCopy(&stats->vf_addr,
                                &(obj->u.diskdef->vf_addr));
        stats->queue_num = 1;
        if (obj->u.diskdef->queue_num)
            stats->queue_num = obj->u.diskdef->queue_num;
    }
    statslist->devs[statslist->ndevs] = stats;
    statslist->ndevs++;
    return 0;

}

virSNICDevStatsListPtr
virSnicDevObjListGetDevStats(virSnicDevObjListPtr list)
{
    size_t size;
    virSNICDevStatsListPtr statslist = g_new0(virSNICDevStatsList, 1);;

    if (!list || !list->objs)
        return statslist;

    virObjectRWLockWrite(list);
    size = virHashSize(list->objs);
    if (size) {
        statslist->devs = g_new0(virSNICDevStatsPtr, size);
        virHashForEach(list->objs, virSnicDevObjListGetStatCallback, statslist);
    }
    virObjectRWUnlock(list);

    return statslist;
}


struct virSnicDevObjListIterData {
    virSnicDevObjListIterator callback;
    void *opaque;
    int ret;
};


static int
virSnicDevObjListHelper(void *payload,
                        const char *name G_GNUC_UNUSED,
                        void *opaque)
{
    struct virSnicDevObjListIterData *data = opaque;

    if (data->callback(payload, data->opaque) < 0)
        data->ret = -1;
    return 0;
}


int virSnicDevObjListForEach(virSnicDevObjListPtr list,
                             virSnicDevObjListIterator callback,
                             void *opaque)
{
    struct virSnicDevObjListIterData data = {
        callback, opaque, 0,
    };

    if (!list || !list->objs)
        return 0;

    virObjectRWLockWrite(list);
    virHashForEach(list->objs, virSnicDevObjListHelper, &data);
    virObjectRWUnlock(list);
    return data.ret;
}
