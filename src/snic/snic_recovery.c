/*
 * snic_recovery: SNIC recovery module
 *
 * Copyright (C) 2023 Guoyi Tu <tugy@chinatelecom.cn>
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

#include "virerror.h"
#include "virlog.h"
#include "viralloc.h"
#include "virjson.h"
#include "snic_recovery.h"
#include "snic_event.h"
#include "snic_common.h"
#include "snic_agent.h"
#include "snic_vdpa.h"
#include "snic_bf2.h"

#define VIR_FROM_THIS VIR_FROM_JSONRPC
VIR_LOG_INIT("snic.recovery");


typedef struct SnicRecSyncStats
{
    bool isVdpaStats;
    virSNICDevQueryListPtr queryList;
    virSNICDevQueryListPtr abnormalList;
} SnicRecSyncStats;


typedef enum {
    SNIC_REC_SYNC_FLAG_NET = 0x1,
    SNIC_REC_SYNC_FLAG_BLK = 0x10,
    SNIC_REC_SYNC_FLAG_ALL = 0x11,
} SnicRecSyncFlag;

static void SnicDevsSyncStatsFree(SnicRecSyncStats *stats)
{
    if (!stats) {
        return;
    }
    virSNICDevQueryListFree(stats->queryList);
    virSNICDevQueryListFree(stats->abnormalList);
}

static int
SnicRecIterateSnicDevs(virSnicDevObjPtr snicdev,
                       void *apaque)
{
    SnicRecSyncStats *stats = apaque;
    virSNICDevQueryListPtr queryList = stats->queryList;
    virPCIDeviceAddressPtr vf_addr;
    const char *uuid;
    const char *unix_path;
    virSNICDevQueryItemPtr item;
    int i;
    virSNICDevStatus abnormalStatus = stats->isVdpaStats ?
                                        VIR_SNIC_DEV_STATUS_VDPA_ABNORMAL :
                                        VIR_SNIC_DEV_STATUS_AGENT_ABNORMAL;;

    if (snicdev->dev_type == SNIC_DEVICE_TYPE_NET) {
        vf_addr = &(snicdev->u.def->vf_addr);
        uuid = snicdev->u.def->port_uuid;
        unix_path = snicdev->u.def->unix_path;
    } else {
        vf_addr = &(snicdev->u.diskdef->vf_addr);
        uuid = snicdev->u.diskdef->attachmentid;
        unix_path = snicdev->u.diskdef->unix_path;
    }
    snicdev->status |= abnormalStatus;
    for(i = 0; i < queryList->nitems; i++) {
        if (virPCIDeviceAddressEqual(&queryList->items[i]->vf_addr, vf_addr) &&
                ((!stats->isVdpaStats && !strcmp(queryList->items[i]->uuid, uuid)) ||
                 (stats->isVdpaStats && !strcmp(queryList->items[i]->unix_path, unix_path)))) {
            queryList->items[i]->inuse = true;
            if (queryList->items[i]->status == VIR_SNIC_DEV_STATUS_NORMAL) {
                snicdev->status &= ~abnormalStatus;
            }
            break;
        }
    }
    if (snicdev->status & abnormalStatus) {
        item = g_new0(virSNICDevQueryItem, 1);
        item->dev_type = snicdev->dev_type;
        virPCIDeviceAddressCopy(&item->vf_addr, vf_addr);
        strcpy(item->uuid, uuid);
        stats->abnormalList->items[stats->abnormalList->nitems++] = item;
    }
    return 0;
}


static int SnicRecCleanAgentState(virSNICDevQueryListPtr queryList)
{
    virSNICDevQueryItemPtr item;
    char *vf_str;
    int i;

    for (i = 0; i < queryList->nitems; i++) {
        item = queryList->items[i];
        if (!item->inuse) {
            vf_str = virPCIDeviceAddressAsString(&item->vf_addr);
            /**
             * FIXME: If detach failed, create a snicdev obj to record this dangling vf
             */
            if (item->dev_type == SNIC_DEVICE_TYPE_NET) {
                /*
                 * FIXME: Detach network
                 */
                ;
            } else {
                if (SnicAgentDetachVolume(vf_str, item->uuid) < 0) {
                    VIR_ERROR("Failed to delete unused snic %s %s, dev %s",
                               item->dev_type == SNIC_DEVICE_TYPE_NET ? "net dev, portuuid" : "blk dev, attachmentid",
                                    item->uuid, vf_str);
                }
            }
            g_free(vf_str);
        }
    }

    return 0;
}


static int SnicRecSyncAgentState(virSNICDevQueryListPtr abnormalList, SnicRecSyncFlag flag)
{
     virSnicDevObjListPtr devList = virSnicBF2GetSnicDevObjList();
     virSnicDevObjPtr devObj;
     virSNICDevQueryItemPtr item;
     char *vf_str;
     int i;
     int ret;

     for (i = 0; i < abnormalList->nitems; i++) {
         item = abnormalList->items[i];
         devObj = virSnicDevObjListLookupByUUID(devList, item->uuid);
         if (devObj && (devObj->status & VIR_SNIC_DEV_STATUS_AGENT_ABNORMAL)) {
             if ((item->dev_type == SNIC_DEVICE_TYPE_NET) && (flag & SNIC_REC_SYNC_FLAG_NET)) {
                 ret = SnicAgentAttachUserNetwork(devObj->u.def);
             } else if ((item->dev_type == SNIC_DEVICE_TYPE_BLK) && (flag & SNIC_REC_SYNC_FLAG_BLK)) {
                 ret = SnicAgentAttachVolume(devObj->u.diskdef);
             } else {
                 goto releaseobj;
             }
             if (ret < 0) {
                 vf_str = virPCIDeviceAddressAsString(&item->vf_addr);
                 VIR_ERROR("Failed to sync snic %s %s, dev %s",
                           item->dev_type == SNIC_DEVICE_TYPE_NET ? "net dev, portuuid" : "blk dev, attachmentid",
                           item->uuid, vf_str);
                 g_free(vf_str);
             } else {
                 devObj->status &= ~VIR_SNIC_DEV_STATUS_AGENT_ABNORMAL;
             }
         }
releaseobj:
        if (devObj) {
            virSnicDevObjEndAPI(&devObj);
        }
     }
     return 0;
}


static int SnicRecCleanVdpaState(virSNICDevQueryListPtr queryList)
{
    virSNICDevQueryItemPtr item;
    char *vf_str;
    int i;

    for (i = 0; i < queryList->nitems; i++) {
        item = queryList->items[i];
        if (!item->inuse) {
            vf_str = virPCIDeviceAddressAsString(&item->vf_addr);
            /**
             * FIXME: If detach failed, create a snicdev obj to record this dangling vf
             */
            if (SnicVdpaDelVF(vf_str) < 0) {
                VIR_ERROR("Failed to delete unused %s with vdpa, vf: %s",
                        item->dev_type == SNIC_DEVICE_TYPE_NET ? "net dev" : "blk dev",
                                vf_str);
            }
            g_free(vf_str);
        }
    }

    return 0;
}


static int SnicRecSyncVdpaState(virSNICDevQueryListPtr abnormalList, SnicRecSyncFlag flag)
{
     virSnicDevObjListPtr devList = virSnicBF2GetSnicDevObjList();
     virSnicDevObjPtr devObj;
     virSNICDevQueryItemPtr item;
     char *unix_path;
     char *vf_str;
     int i;
     int ret;

     for (i = 0; i < abnormalList->nitems; i++) {
         item = abnormalList->items[i];
         devObj = virSnicDevObjListLookupByUUID(devList, item->uuid);
         if (devObj && (devObj->status & VIR_SNIC_DEV_STATUS_VDPA_ABNORMAL)) {
             if ((item->dev_type == SNIC_DEVICE_TYPE_NET) && (flag & SNIC_REC_SYNC_FLAG_NET)) {
                 unix_path = devObj->u.def->unix_path;
             } else if ((item->dev_type == SNIC_DEVICE_TYPE_BLK) && (flag & SNIC_REC_SYNC_FLAG_BLK)) {
                 unix_path = devObj->u.diskdef->unix_path;;
             } else {
                 goto releaseobj;
             }
             vf_str = virPCIDeviceAddressAsString(&item->vf_addr);
             ret = SnicVdpaAddVF(unix_path, vf_str);
             g_free(vf_str);
             if (ret < 0) {
                 VIR_ERROR("Failed to sync %s with vdpa, vf: %s path: %s",
                           item->dev_type == SNIC_DEVICE_TYPE_NET ? "net dev" : "blk dev",
                           vf_str, unix_path);
             } else {
                 devObj->status &= ~VIR_SNIC_DEV_STATUS_VDPA_ABNORMAL;
             }

         }
releaseobj:
         if (devObj) {
             virSnicDevObjEndAPI(&devObj);
         }
     }
     return 0;
}


int SnicRecSyncState(void)
{
    SnicRecSyncStats *snicStats = g_new0(SnicRecSyncStats, 1);
    SnicRecSyncStats *vdpaStats = g_new0(SnicRecSyncStats, 1);
    virSnicDevObjListPtr devList = virSnicBF2GetSnicDevObjList();

    snicStats->queryList = SnicAgentQuery();
    if (!snicStats->queryList) {
        VIR_ERROR("Cann't query snic devs from snic-agent");
        return -1;
    }
    snicStats->abnormalList = g_new0(virSNICDevQueryList, 1);
    snicStats->abnormalList->items = g_new0(virSNICDevQueryItemPtr, SNIC_MAX_VFS);
    virSnicDevObjListForEach(devList,
                             SnicRecIterateSnicDevs,
                             snicStats);

    vdpaStats->queryList = SnicVdpaQuery();
    vdpaStats->abnormalList = g_new0(virSNICDevQueryList, 1);
    vdpaStats->abnormalList->items = g_new0(virSNICDevQueryItemPtr, SNIC_MAX_VFS);
    virSnicDevObjListForEach(devList,
                             SnicRecIterateSnicDevs,
                             vdpaStats);

    SnicRecSyncAgentState(snicStats->abnormalList, SNIC_REC_SYNC_FLAG_ALL);
    SnicRecSyncVdpaState(vdpaStats->abnormalList, SNIC_REC_SYNC_FLAG_ALL);

    SnicRecCleanVdpaState(vdpaStats->queryList);
    SnicRecCleanAgentState(snicStats->queryList);

    SnicDevsSyncStatsFree(snicStats);
    SnicDevsSyncStatsFree(vdpaStats);
    return 0;
}

