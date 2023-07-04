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
#include "virthread.h"
#include "snic_recovery.h"
#include "snic_event.h"
#include "snic_common.h"
#include "snic_agent.h"
#include "snic_vdpa.h"
#include "snic_bf2.h"

#define VIR_FROM_THIS VIR_FROM_JSONRPC
VIR_LOG_INIT("snic.recovery");

static virMutex syncLock = VIR_MUTEX_INITIALIZER;

typedef struct SnicRecSyncStats
{
    bool isVdpaStats;
    virSNICDevQueryListPtr queryList;
    virSNICDevQueryListPtr abnormalList;
} SnicRecSyncStats;


typedef enum {
    SNIC_REC_SYNC_FLAG_NET = 0x1,
    SNIC_REC_SYNC_FLAG_BLK = 0x2,
    SNIC_REC_SYNC_FLAG_ALL = SNIC_REC_SYNC_FLAG_NET | SNIC_REC_SYNC_FLAG_BLK,
} SnicRecSyncFlag;

static SnicRecSyncFlag vdpaSyncFlag;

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
                                        VIR_SNIC_DEV_STATUS_AGENT_ABNORMAL;

    if (snicdev->dev_type == SNIC_DEVICE_TYPE_NET) {
        vf_addr = &(snicdev->u.def->vf_addr);
        uuid = snicdev->u.def->port_uuid;
        unix_path = snicdev->u.def->unix_path;
    } else {
        vf_addr = &(snicdev->u.diskdef->vf_addr);
        uuid = snicdev->u.diskdef->attachmentid;
        unix_path = snicdev->u.diskdef->unix_path;
    }

    VIR_INFO("Iterate snic dev obj for %s, type %d, vf "VIR_PCI_DEVICE_ADDRESS_FMT
             ", uuid %s, unix_path %s, status %d",
             stats->isVdpaStats ? "vdpa" : "snic-agent", snicdev->dev_type,
             vf_addr->domain, vf_addr->bus, vf_addr->slot, vf_addr->function,
             uuid, unix_path, snicdev->status);

    /* if vf is in dangling status, we just leave the item in unused status
     * that's in the queryList, the vf will be deleted at soon */
    if (snicdev->status & VIR_SNIC_DEV_STATUS_DANGLING_MASK) {
        return 0;
    }

    snicdev->status |= abnormalStatus;
    for(i = 0; i < queryList->nitems; i++) {
        if (virPCIDeviceAddressEqual(&queryList->items[i]->vf_addr, vf_addr) &&
            ((!stats->isVdpaStats && !strcmp(queryList->items[i]->uuid, uuid)) ||
             (stats->isVdpaStats && !strcmp(queryList->items[i]->unix_path, unix_path)))) {
            if (virSnicDevObjIsDangling(snicdev)) {
                virSnicDevSetDanglingStatus(snicdev, stats->isVdpaStats ? VIR_SNIC_DEV_STATUS_VDPA_DANGLING :
                                                                          VIR_SNIC_DEV_STATUS_AGENT_DANGLING);
                VIR_INFO("snic dev obj status checked. vf "VIR_PCI_DEVICE_ADDRESS_FMT", status %d(dangling)",
                         vf_addr->domain, vf_addr->bus, vf_addr->slot, vf_addr->function,
                         snicdev->status);
            } else {
                queryList->items[i]->inuse = true;
                if (queryList->items[i]->status == VIR_SNIC_DEV_STATUS_NORMAL) {
                    VIR_INFO("snic dev obj status checked. vf "VIR_PCI_DEVICE_ADDRESS_FMT", status %d(normal)",
                             vf_addr->domain, vf_addr->bus, vf_addr->slot, vf_addr->function,
                             snicdev->status);
                    snicdev->status &= ~abnormalStatus;
                }
            }
            break;
        }
    }
    if (snicdev->status & abnormalStatus) {
        VIR_INFO("snic dev obj status checked. vf "VIR_PCI_DEVICE_ADDRESS_FMT", status %d(abnormal)",
                 vf_addr->domain, vf_addr->bus, vf_addr->slot, vf_addr->function,
                 snicdev->status);
        item = g_new0(virSNICDevQueryItem, 1);
        item->dev_type = snicdev->dev_type;
        virPCIDeviceAddressCopy(&item->vf_addr, vf_addr);
        strcpy(item->uuid, uuid);
        stats->abnormalList->items[stats->abnormalList->nitems++] = item;
    }
    return 0;
}


static int
SnicRecAddDanglingSnicDevObj(virPCIDeviceAddressPtr vf_addr,
                          const char *uuid,
                          virSNICDevStatus status,
                          virSnicDeviceTyper type)
{
    virSnicDevObjListPtr devList = virSnicBF2GetSnicDevObjList();
    virSnicDevObjPtr sdevObj = NULL;
    virSNICNetDefPtr snicnet = NULL;
    virSNICDiskDefPtr snicblk = NULL;
    g_autofree char *newUuid = NULL;

    if (type == SNIC_DEVICE_TYPE_NET) {
        snicnet = g_new0(virSNICNetDef, 1);
        snprintf(snicnet->port_uuid, sizeof(snicnet->port_uuid), "%s", uuid);
        virPCIDeviceAddressCopy(&(snicnet->vf_addr), vf_addr);

        newUuid = virSNICMakeDanglingUUID(uuid);
        sdevObj = virSnicDevObjListAssignNetDef(devList, newUuid, snicnet);
        if (!sdevObj) {
            virSNICNetDefFree(snicnet);
            return -1;
        }

    } else {
        snicblk = g_new0(virSNICDiskDef, 1);
        snprintf(snicblk->attachmentid, sizeof(snicblk->attachmentid), "%s", uuid);
        virPCIDeviceAddressCopy(&(snicblk->vf_addr), vf_addr);

        newUuid = virSNICMakeDanglingUUID(uuid);
        sdevObj = virSnicDevObjListAssignDiskDef(devList, newUuid, snicblk);
        if (!sdevObj) {
            virSNICDiskDefFree(snicblk);
            return -1;
        }
    }
    sdevObj->status |= status;
    virSnicDevObjEndAPI(&sdevObj);
    return 0;
}

static int SnicRecCleanAgentState(virSNICDevQueryListPtr queryList, SnicRecSyncFlag flag)
{
    virSnicDevObjListPtr devList = virSnicBF2GetSnicDevObjList();
    virSNICDevQueryItemPtr item;
    virSnicDevObjPtr devObj;
    char *newUuid;
    char *vf_str;
    int i;
    int ret;

    VIR_INFO("Deleting unused vfs from snic-agent");
    for (i = 0; i < queryList->nitems; i++) {
        item = queryList->items[i];
        if (!item->inuse &&
            ((item->dev_type == SNIC_DEVICE_TYPE_NET && (flag & SNIC_REC_SYNC_FLAG_NET)) ||
             (item->dev_type == SNIC_DEVICE_TYPE_BLK && (flag & SNIC_REC_SYNC_FLAG_BLK)))) {
            newUuid = virSNICMakeDanglingUUID(item->uuid);
            devObj = virSnicDevObjListLookupByUUID(devList, newUuid);
            vf_str = virPCIDeviceAddressAsString(&item->vf_addr);
            VIR_INFO("Deleting unused %s vf %s from snic-agent",
                     item->dev_type == SNIC_DEVICE_TYPE_NET ? "net" : "blk",
                     vf_str);
            if (item->dev_type == SNIC_DEVICE_TYPE_NET) {
                ret = SnicAgentDetachUserNetwork(item->uuid);
            } else {
                ret = SnicAgentDetachVolume(vf_str, item->uuid);
            }
            if (ret < 0) {
                VIR_ERROR("Failed to delete unused snic %s dev(uuid=%s, vf=%s), set status to AGENT_DANGLING",
                           item->dev_type == SNIC_DEVICE_TYPE_NET ? "net" : "blk",
                           item->uuid, vf_str);
                if (!devObj) {
                    if (SnicRecAddDanglingSnicDevObj(&item->vf_addr, item->uuid,
                                                     VIR_SNIC_DEV_STATUS_AGENT_DANGLING,
                                                     item->dev_type) < 0) {
                        VIR_ERROR("Failed to add dangling snic dev object for agent, uuid %s dev %s",
                                  item->uuid, vf_str);
                    }
                } else {
                    virSnicDevSetDanglingStatus(devObj, VIR_SNIC_DEV_STATUS_AGENT_DANGLING);
                    virSnicDevObjEndAPI(&devObj);
                }
            } else if (devObj) {
                devObj->status &= ~VIR_SNIC_DEV_STATUS_AGENT_DANGLING;
                if (!(devObj->status & VIR_SNIC_DEV_STATUS_DANGLING_MASK)) {
                    virSnicDevObjListRemove(devList, devObj);
                    virSnicDevObjEndAPI(&devObj);
                }
            }
            VIR_FREE(newUuid);
            VIR_FREE(vf_str);
        }
    }

    return 0;
}


static int SnicRecSyncAgentState(virSNICDevQueryListPtr abnormalList, SnicRecSyncFlag flag)
{
     virSnicDevObjListPtr devList = virSnicBF2GetSnicDevObjList();
     virSnicDevObjPtr devObj;
     virSNICDevQueryItemPtr item;
     int i;
     int ret;

     VIR_INFO("Try to sync abnormal vfs with snic-agent, abnormal items %zu, flag %d",
              abnormalList->nitems, flag);
     for (i = 0; i < abnormalList->nitems; i++) {
         item = abnormalList->items[i];
         devObj = virSnicDevObjListLookupByUUID(devList, item->uuid);
         if (devObj && (devObj->status & VIR_SNIC_DEV_STATUS_AGENT_ABNORMAL)) {
             VIR_INFO("Syncing %s vf "VIR_PCI_DEVICE_ADDRESS_FMT" with vdpa",
                      item->dev_type == SNIC_DEVICE_TYPE_NET ? "net": "blk",
                      item->vf_addr.domain, item->vf_addr.bus,
                      item->vf_addr.slot, item->vf_addr.function);
             if ((item->dev_type == SNIC_DEVICE_TYPE_NET) && (flag & SNIC_REC_SYNC_FLAG_NET)) {
                 ret = SnicAgentAttachUserNetwork(devObj->u.def);
             } else if ((item->dev_type == SNIC_DEVICE_TYPE_BLK) && (flag & SNIC_REC_SYNC_FLAG_BLK)) {
                 ret = SnicAgentAttachVolume(devObj->u.diskdef);
             } else {
                 goto releaseobj;
             }
             if (ret < 0) {
                 VIR_ERROR("Failed to sync snic %s dev, (uuid=%s, vf="
                           VIR_PCI_DEVICE_ADDRESS_FMT") with sync-agent",
                           item->dev_type == SNIC_DEVICE_TYPE_NET ? "net" : "blk",
                           item->uuid, item->vf_addr.domain, item->vf_addr.bus,
                           item->vf_addr.slot, item->vf_addr.function);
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


static int SnicRecCleanVdpaState(virSNICDevQueryListPtr queryList, SnicRecSyncFlag flag)
{
    virSnicDevObjListPtr devList = virSnicBF2GetSnicDevObjList();
    virSNICDevQueryItemPtr item;
    virSnicDevObjPtr devObj;
    const char *clnt_id;
    char *unix_path = NULL;
    char *newUuid;
    char *vf_str;
    int i;

    VIR_INFO("Deleting unused vfs from vdpa, flag %d", flag);
    for (i = 0; i < queryList->nitems; i++) {
        item = queryList->items[i];
        if (!item->inuse &&
            ((item->dev_type == SNIC_DEVICE_TYPE_NET && (flag & SNIC_REC_SYNC_FLAG_NET)) ||
             (item->dev_type == SNIC_DEVICE_TYPE_BLK && (flag & SNIC_REC_SYNC_FLAG_BLK)))) {
            newUuid = virSNICMakeDanglingUUID(item->uuid);
            devObj = virSnicDevObjListLookupByUUID(devList, newUuid);
            vf_str = virPCIDeviceAddressAsString(&item->vf_addr);
            if (item->dev_type == SNIC_DEVICE_TYPE_NET) {
                 unix_path = devObj ? devObj->u.def->unix_path : NULL;
                 clnt_id = "rec_net";
            } else {
                 unix_path = devObj ? devObj->u.diskdef->unix_path : NULL;
                 clnt_id = "rec_blk";
            }
            VIR_INFO("Deleting unused %s vf %s from vdpa",
                     item->dev_type == SNIC_DEVICE_TYPE_NET ? "net" :"blk",
                     vf_str);
            if (SnicVdpaDelVF(unix_path, vf_str, NULL, clnt_id) < 0) {
                VIR_ERROR("Failed to delete unused %s with vdpa, vf: %s path: %s, set status to VDPA_DANGLING",
                          item->dev_type == SNIC_DEVICE_TYPE_NET ? "net dev" : "blk dev", vf_str, unix_path);
                if (!devObj) {
                    if (SnicRecAddDanglingSnicDevObj(&item->vf_addr, item->uuid,
                                                     VIR_SNIC_DEV_STATUS_VDPA_DANGLING,
                                                     item->dev_type) < 0) {
                        VIR_ERROR("Failed to add dangling snic dev object for vdpa, uuid %s dev %s",
                                  item->uuid, vf_str);
                    }
                } else {
                    virSnicDevSetDanglingStatus(devObj, VIR_SNIC_DEV_STATUS_VDPA_DANGLING);
                    virSnicDevObjEndAPI(&devObj);
                }
            } else if (devObj) {
                devObj->status &= ~VIR_SNIC_DEV_STATUS_VDPA_DANGLING;
                if (!(devObj->status & VIR_SNIC_DEV_STATUS_DANGLING_MASK)) {
                    virSnicDevObjListRemove(devList, devObj);
                    virSnicDevObjEndAPI(&devObj);
                }
            }
            VIR_FREE(newUuid);
            VIR_FREE(vf_str);
        }
    }

    return 0;
}


static int SnicRecSyncVdpaState(virSNICDevQueryListPtr abnormalList, SnicRecSyncFlag flag)
{
     virSnicDevObjListPtr devList = virSnicBF2GetSnicDevObjList();
     virSnicDevObjPtr devObj;
     virSNICDevQueryItemPtr item;
     const char *clnt_id;
     char *unix_path;
     char *vf_str;
     int i;
     int ret;

     VIR_INFO("Try to sync abnormal vfs with vdpa, abnormal items %zu, flag %d",
              abnormalList->nitems, flag);
     for (i = 0; i < abnormalList->nitems; i++) {
         item = abnormalList->items[i];
         devObj = virSnicDevObjListLookupByUUID(devList, item->uuid);
         if (devObj && (devObj->status & VIR_SNIC_DEV_STATUS_VDPA_ABNORMAL)) {
             if ((item->dev_type == SNIC_DEVICE_TYPE_NET) && (flag & SNIC_REC_SYNC_FLAG_NET)) {
                 unix_path = devObj->u.def->unix_path;
                 clnt_id = "rec_net";
             } else if ((item->dev_type == SNIC_DEVICE_TYPE_BLK) && (flag & SNIC_REC_SYNC_FLAG_BLK)) {
                 unix_path = devObj->u.diskdef->unix_path;;
                 clnt_id = "rec_blk";
             } else {
                 goto releaseobj;
             }
             vf_str = virPCIDeviceAddressAsString(&item->vf_addr);
             VIR_INFO("Syncing %s vf %s with vdpa",
                      item->dev_type == SNIC_DEVICE_TYPE_NET ? "net" : "blk",
                      vf_str);
             ret = SnicVdpaAddVF(unix_path, vf_str, NULL, clnt_id);
             if (ret < 0) {
                 VIR_ERROR("Failed to sync %s with vdpa, vf: %s path: %s",
                           item->dev_type == SNIC_DEVICE_TYPE_NET ? "net dev" : "blk dev",
                           vf_str, unix_path);
             } else {
                 devObj->status &= ~VIR_SNIC_DEV_STATUS_VDPA_ABNORMAL;
             }
             VIR_FREE(vf_str);
         }
releaseobj:
         if (devObj) {
             virSnicDevObjEndAPI(&devObj);
         }
     }
     return 0;
}


static SnicRecSyncStats *SnicRecRefreshStats(bool isVdpa)
{
    virSnicDevObjListPtr devList = virSnicBF2GetSnicDevObjList();
    SnicRecSyncStats *syncStats = g_new0(SnicRecSyncStats, 1);

    VIR_INFO("Refreshing vf dev stats for %s", isVdpa ? "vdpa" : "snic-agent");
    syncStats->isVdpaStats = isVdpa;
    if (isVdpa) {
        syncStats->queryList = SnicVdpaQuery();
    } else {
        syncStats->queryList = SnicAgentQuery();
    }
    if (!syncStats->queryList) {
        SnicDevsSyncStatsFree(syncStats);
        VIR_ERROR("Can't query snic devs from %s", isVdpa ? "vdpa" : "snic-agent");
        return NULL;
    }
    syncStats->abnormalList = g_new0(virSNICDevQueryList, 1);
    syncStats->abnormalList->items = g_new0(virSNICDevQueryItemPtr, SNIC_MAX_VFS);
    virSnicDevObjListForEach(devList,
                             SnicRecIterateSnicDevs,
                             syncStats);
    VIR_INFO("%s vf dev stats refreshed , total query items %zu, abnormal items %zu",
             isVdpa ? "vdpa" : "snic-agent", syncStats->queryList->nitems,
             syncStats->abnormalList->nitems);
    return syncStats;
}


static int
SnicRecIterateDanglingSnicDevs(virSnicDevObjPtr snicdev,
                               void *apaque)
{
    virSNICDevQueryListPtr list = apaque;
    virSNICDevQueryItemPtr item;
    virPCIDeviceAddressPtr vf_addr;
    const char *uuid;

    if (snicdev->status & VIR_SNIC_DEV_STATUS_DANGLING_MASK) {
        item = g_new0(virSNICDevQueryItem, 1);
        item->dev_type = snicdev->dev_type;

        if (snicdev->dev_type == SNIC_DEVICE_TYPE_NET) {
            vf_addr = &(snicdev->u.def->vf_addr);
            uuid = snicdev->u.def->port_uuid;
        } else {
            vf_addr = &(snicdev->u.diskdef->vf_addr);
            uuid = snicdev->u.diskdef->attachmentid;
        }

        virPCIDeviceAddressCopy(&item->vf_addr, vf_addr);
        strcpy(item->uuid, uuid);
        list->items[list->nitems++] = item;
    }

    return 0;
}


/* Fix the dangling snicdev objects that doesn't exist in vdpa or snic-agent */
static int
SnicRecCleanDanglingDevs(virSNICDevQueryListPtr agentList,
                         virSNICDevQueryListPtr vdpaList)
{
    virSnicDevObjListPtr devList = virSnicBF2GetSnicDevObjList();
    virSNICDevQueryListPtr danglingList;
    virSnicDevObjPtr snicDev;
    int i, j;

    VIR_INFO("Try to remove all dangling vfs that only exist in the snic dev object list");
    if (!agentList || !vdpaList) {
        return 0;
    }

    danglingList = g_new0(virSNICDevQueryList, 1);
    danglingList->items = g_new0(virSNICDevQueryItemPtr, SNIC_MAX_VFS);
    virSnicDevObjListForEach(devList,
                             SnicRecIterateDanglingSnicDevs,
                             danglingList);

    /* Find all the dangling objs that only exist in libvirt and delete it */
    for (i = 0; i < danglingList->nitems; i++) {
        for (j = 0; j < agentList->nitems; j++) {
            if (virPCIDeviceAddressEqual(&danglingList->items[i]->vf_addr,
                                         &agentList->items[j]->vf_addr) &&
               !strcmp(danglingList->items[i]->uuid, agentList->items[j]->uuid)) {
                break;
            }
        }
        if (j != agentList->nitems) {
            continue;
        }

        for (j = 0; j < vdpaList->nitems; j++) {
            if (virPCIDeviceAddressEqual(&danglingList->items[i]->vf_addr,
                    &vdpaList->items[j]->vf_addr)) {
                break;
            }
        }
        if (j != vdpaList->nitems) {
            continue;
        }
        VIR_INFO("Delete vf " VIR_PCI_DEVICE_ADDRESS_FMT " from snic dev object list",
                 danglingList->items[i]->vf_addr.domain,
                 danglingList->items[i]->vf_addr.bus,
                 danglingList->items[i]->vf_addr.slot,
                 danglingList->items[i]->vf_addr.function);
        snicDev = virSnicDevObjListLookupByUUID(devList, danglingList->items[i]->uuid);
        if (snicDev) {
            virSnicDevObjListRemove(devList, snicDev);
            virSnicDevObjEndAPI(&snicDev);
        }
    }
    return 0;
}


static SnicRecSyncStats *SnicRecGetUpdatedAgentStats(void)
{
    g_autoptr(virSnicData) snicData = NULL;

    snicData = virSnicBF2GetPFDevicesInfo();
    if (!snicData) {
        VIR_ERROR("No SNIC devices found");
        return NULL;
    }
    if (SnicAgentSyncState2(snicData) < 0) {
        VIR_ERROR("Failed to sync state with snic-agent");
        return NULL;
    }
    return SnicRecRefreshStats(false);
}


int SnicRecSyncState(void *opaque)
{
    SnicRecSyncStats *snicStats = NULL;
    SnicRecSyncStats *vdpaStats = NULL;
    virJSONRPCClientPtr vdpaClient = SnicVdpaGetRpcClient();
    virJSONRPCClientPtr snicClient = SnicAgentGetRpcClient();
    bool isVdpa = false;
    int ret = -1;

    if (vdpaClient == opaque) {
        isVdpa = true;
    } else if (snicClient != opaque) {
        return -1;
    }
    virMutexLock(&syncLock);
    VIR_WARN("Start synchronizing state with %s ......", ((virJSONRPCClientPtr)opaque)->name);
    if (isVdpa) {
        vdpaSyncFlag = SNIC_REC_SYNC_FLAG_ALL;
        vdpaStats = SnicRecRefreshStats(true);
        if (!vdpaStats) {
            goto cleanup;
        }

        if (virJSONRPCClientGetState(snicClient) == VIR_JSONRPC_CLIENT_STATE_OK &&
            (snicStats = SnicRecGetUpdatedAgentStats())) {
            VIR_WARN("snic-agent is active, try to sync with snic-agent at first");
            /* Sync blk with snic-agent at first if possible */
            SnicRecSyncAgentState(snicStats->abnormalList, SNIC_REC_SYNC_FLAG_BLK);
            SnicRecSyncVdpaState(vdpaStats->abnormalList, SNIC_REC_SYNC_FLAG_ALL);
            /* Delete vf from vdpa before from snic-agent, otherwise vdpa get
             * stuck for a long time */
            SnicRecCleanVdpaState(vdpaStats->queryList, SNIC_REC_SYNC_FLAG_ALL);

            SnicRecCleanAgentState(snicStats->queryList, SNIC_REC_SYNC_FLAG_BLK);
            vdpaSyncFlag &= ~SNIC_REC_SYNC_FLAG_ALL;
        } else {
            /* If snic-agent is dead, we try to sync net with vdpa only*/
            VIR_WARN("snic-agent is dead, try to sync net vfs with vdpa");
            SnicRecSyncVdpaState(vdpaStats->abnormalList, SNIC_REC_SYNC_FLAG_NET);
            SnicRecCleanVdpaState(vdpaStats->queryList, SNIC_REC_SYNC_FLAG_NET);
            vdpaSyncFlag &= ~SNIC_REC_SYNC_FLAG_NET;
        }
    } else {
        snicStats = SnicRecGetUpdatedAgentStats();
        if (!snicStats) {
            goto cleanup;
        }

        SnicRecSyncAgentState(snicStats->abnormalList, SNIC_REC_SYNC_FLAG_ALL);
        if (virJSONRPCClientGetState(vdpaClient) == VIR_JSONRPC_CLIENT_STATE_OK) {
            vdpaStats = SnicRecRefreshStats(true);
            if (vdpaStats && (vdpaSyncFlag & SNIC_REC_SYNC_FLAG_ALL)) {
                VIR_WARN("vdpa is active, and try to sync with vdpa");
                SnicRecSyncVdpaState(vdpaStats->abnormalList, vdpaSyncFlag);
                SnicRecCleanVdpaState(vdpaStats->queryList, vdpaSyncFlag);
                vdpaSyncFlag &= ~SNIC_REC_SYNC_FLAG_ALL;
            }
        }
        SnicRecCleanAgentState(snicStats->queryList, SNIC_REC_SYNC_FLAG_ALL);
    }

    if (snicStats && vdpaStats) {
        SnicRecCleanDanglingDevs(snicStats->queryList, vdpaStats->queryList);
    }
    VIR_WARN("Synchronizing state with %s successfully", ((virJSONRPCClientPtr)opaque)->name);
    ret = 0;
cleanup:
    virMutexUnlock(&syncLock);
    SnicDevsSyncStatsFree(snicStats);
    SnicDevsSyncStatsFree(vdpaStats);
    return ret;
}

