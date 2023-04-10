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
#include "snic_bf2.h"

#define VIR_FROM_THIS VIR_FROM_JSONRPC
VIR_LOG_INIT("snic.recovery");


typedef struct SnicRecSyncStats
{
    virSNICDevQueryListPtr queryList;
    virSNICDevQueryListPtr abnormalList;
} SnicRecSyncStats;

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
    virSNICDevQueryItemPtr item;
    int i;

    if (snicdev->dev_type == SNIC_DEVICE_TYPE_NET) {
        vf_addr = &(snicdev->u.def->vf_addr);
        uuid = snicdev->u.def->port_uuid;
    } else {
        vf_addr = &(snicdev->u.diskdef->vf_addr);
        uuid = snicdev->u.diskdef->attachmentid;
    }
    snicdev->status |= VIR_SNIC_DEV_STATUS_AGENT_ABNORMAL;
    for(i = 0; i < queryList->nitems; i++) {
        if (virPCIDeviceAddressEqual(&queryList->items[i]->vf_addr, vf_addr) &&
                !strcmp(queryList->items[i]->uuid, uuid)) {
            queryList->items[i]->inuse = true;
            if (queryList->items[i]->status == VIR_SNIC_DEV_STATUS_NORMAL) {
                snicdev->status &= ~VIR_SNIC_DEV_STATUS_AGENT_ABNORMAL;
            }
            break;
        }
    }
    if (snicdev->status & VIR_SNIC_DEV_STATUS_AGENT_ABNORMAL) {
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


static int SnicRecSyncAgentState(virSNICDevQueryListPtr abnormalList)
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
             if (item->dev_type == SNIC_DEVICE_TYPE_NET) {
                 ret = SnicAgentAttachUserNetwork(devObj->u.def);
             } else {
                 ret = SnicAgentAttachVolume(devObj->u.diskdef);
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
             virSnicDevObjEndAPI(&devObj);
         }
     }
     return 0;
}


int SnicRecSyncState(void)
{
    SnicRecSyncStats *snicStats = g_new0(SnicRecSyncStats, 1);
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

    SnicRecCleanAgentState(snicStats->queryList);
    SnicRecSyncAgentState(snicStats->abnormalList);

    SnicDevsSyncStatsFree(snicStats);
    return 0;
}

