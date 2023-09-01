/*
 * snic_vdpa.c: api for snic vdpa management via jsonrpc
 *
 * Copyright (C) 2022 Guoyi Tu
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

#include "snic_vdpa.h"
#include "viralloc.h"
#include "virlog.h"
#include "virjson.h"
#include "snic_heartbeat.h"
#include "snic_agent.h"
#include "snic_event.h"
#include "snic_recovery.h"

#define VIR_FROM_THIS VIR_FROM_SNIC
#define METHOD_SNIC_VDPA_HEARTBEAT "hb"
#define SNIC_VDPA_HEARTBEAT_TIMEOUT_SEC 5

VIR_LOG_INIT("snic.snic_vdpa");

static virJSONRPCClientPtr rpcClient;
static virObjectEventStatePtr evState;
static void *snic_devs;
static char vdpaServiceID[64];

static int
SnicVdpaRequestTimeout(const char *method,
                      virJSONValuePtr params,
                      int timeout,
                      virJSONRPCResponsePtr *resp)
{
    if (!rpcClient) {
        virJSONValueFree(params);
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Snic vdpa unavailable, please start dpdk-vdpa service first");
        return -1;
    }
    return virJSONRPCClientCallMethod(rpcClient, method, params, timeout, resp);
}


static int
SnicVdpaRequest(const char *method,
                 virJSONValuePtr params,
                 virJSONRPCResponsePtr *resp)
{
    return SnicVdpaRequestTimeout(method, params, -1, resp);
}


static int
SnicVdpaCheckError(const char *method, virJSONRPCResponsePtr resp)
{
    const char *error;

    if (resp->code) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "vdpa rpc method '%s' response %d: json rpc internal error: %s",
                       method, resp->code, resp->u.error->message);
        return -1;
    }

    error = virJSONValueObjectGetString(resp->u.result, "Error");
    if (error) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "vdpa rpc method '%s' failed: %s",
                       method, error);
        return -1;
    }

    return 0;
}

static int
SnicVdpaHandleHeartbeat(void *opaque G_GNUC_UNUSED)
{
    g_autoptr(virJSONRPCResponse) resp = NULL;
    const char *uuid = NULL;
    virJSONValuePtr params = NULL;

    VIR_DEBUG("Send heartbeat request to snic vdpa {ip:%s, port:%s}",
              rpcClient->ip, rpcClient->port);

    if (virJSONValueObjectCreate(&params,
                                 "s:action", METHOD_SNIC_VDPA_HEARTBEAT,
                                 NULL) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create parameters for method '%s'",
                       METHOD_SNIC_VDPA_HEARTBEAT);
        return -1;
    }

    if (SnicVdpaRequestTimeout(METHOD_SNIC_VDPA_HEARTBEAT, params, SNIC_VDPA_HEARTBEAT_TIMEOUT_SEC, &resp) < 0) {
        return -1;
    }

    if (SnicVdpaCheckError(METHOD_SNIC_VDPA_HEARTBEAT, resp) < 0) {
        return -1;
    }

    uuid = virJSONValueObjectGetString(resp->u.result, "Success");
    if (uuid == NULL || !uuid[0]) {
        VIR_ERROR("Snic vdpa heartbeat no uuid");
        return -1;
    }

    VIR_DEBUG("vdpa server uuid %s", uuid);
    if (strcmp(vdpaServiceID, uuid) != 0) {
        VIR_WARN("Snic vdpa service restarted, uuid {%s} -> {%s}",
                 vdpaServiceID, uuid);
        snprintf(vdpaServiceID, sizeof(vdpaServiceID), "%s", uuid);
        return 1;
    }

    return 0;
}


static void
SnicVdpaStateChanged(void *apaque G_GNUC_UNUSED,
                     bool isDead)
{
    virObjectEventPtr event;

    event = SnicVdpaEventNew(isDead ? VIR_SNIC_VDPA_EVENT_TYPE_DISCONNECTED: VIR_SNIC_VDPA_EVENT_TYPE_CONNECTED,
                             rpcClient->ip,
                             rpcClient->port);
    if (event) {
        virObjectEventStateQueue(evState, event);
        VIR_WARN("Snic vdpa {ip:%s, port:%s} %s event",
                 rpcClient->ip, rpcClient->port,
                 isDead ? "disconnected": "connected");
    } else {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create snic vdpa event");
    }
}


typedef struct SnicVdpaSyncStateParams {
    virJSONValuePtr params;
    size_t ndev_net;
    size_t ndev_blk;
} SnicVdpaSyncStateParams;

static int SnicVdpaIterateSnicDevs(virSnicDevObjPtr snicdev,
                                   void *opaque)
{
    SnicVdpaSyncStateParams *syncParams = opaque;
    virJSONValuePtr params = syncParams->params;
    g_autoptr(virJSONValue) vfparam = NULL;
    virSNICNetDefPtr netdef = snicdev->u.def;
    virSNICDiskDefPtr diskdef = snicdev->u.diskdef;
    g_autofree char *bdf_str = NULL;

    if (snicdev->dev_type == SNIC_DEVICE_TYPE_NET) {
        bdf_str = virPCIDeviceAddressAsString(&(netdef->vf_addr));
        if (virJSONValueObjectCreate(&vfparam,
                                     "s:vfdev", bdf_str,
                                     "s:socket_file", netdef->unix_path,
                                     "b:type", false,
                                     NULL) < 0) {
            VIR_WARN("Failed to create vdpa vf param for port '%s'",
                     netdef->port_name);
        }
        if (virJSONValueArrayAppend(params, vfparam) < 0) {
            VIR_WARN("Failed to append vdpa vf param for port '%s'",
                     netdef->port_name);
            return -1;
        }
        syncParams->ndev_net++;
        vfparam = NULL;
        VIR_WARN("sync vdpa vf %s %s for port '%s'",
                  bdf_str, netdef->unix_path, netdef->port_name);
    } else {
        bdf_str = virPCIDeviceAddressAsString(&(diskdef->vf_addr));
        if (virJSONValueObjectCreate(&vfparam,
                                     "s:vfdev", bdf_str,
                                     "s:socket_file", diskdef->unix_path,
                                     "b:type", true,
                                     NULL) < 0) {
            VIR_WARN("Failed to create vdpa vf param for attach '%s'",
                     diskdef->attachmentid);
        }
        if (virJSONValueArrayAppend(params, vfparam) < 0) {
            VIR_WARN("Failed to append vdpa vf param for attach '%s'",
                     diskdef->attachmentid);
            return -1;
        }
        syncParams->ndev_blk++;
        vfparam = NULL;
        VIR_WARN("sync vdpa vf %s %s for attach '%s'",
                  bdf_str, diskdef->unix_path, diskdef->attachmentid);
    }

    return 0;
}

/*
 * Return 0 if sync successfully, otherwise -1
 */
__attribute__((unused))
static int
SnicVdpaSyncState(void *opaque G_GNUC_UNUSED)
{
    const char *method = "vf";
    SnicAgentSyncCtl ctl = {0};
    int syncflags = SNIC_RPC_SYNC_VF_ALL;
    virJSONValuePtr params = NULL;
    SnicVdpaSyncStateParams syncParams = {0};
    g_autoptr(virJSONRPCResponse) resp = NULL;

    if (!snic_devs) {
        return 0;
    }
    VIR_WARN("Start synchronizing state with vdpa");
    syncParams.params = virJSONValueNewArray();
    virSnicDevObjListForEach(snic_devs,
                             SnicVdpaIterateSnicDevs,
                             &syncParams);

    if (!syncParams.ndev_net && !syncParams.ndev_blk) {
        virJSONValueFree(syncParams.params);
        VIR_WARN("Sync nothing with vdpa");
        return 0;
    }
    ctl.flags = SNIC_RPC_SYNC_VF_BLK;
    if (syncParams.ndev_blk &&
        SnicAgentSyncState((void *)&ctl) < 0) {
        VIR_ERROR("Sync blk state to snic-agent failed with rpc %sok",
                  !ctl.rpc_ok ? "not " : "");
        syncflags = SNIC_RPC_SYNC_VF_NET;
    }
    if (virJSONValueObjectCreate(&params,
                                 "s:action", method,
                                 "b:sync", true,
                                 "u:flags", syncflags,
                                 "a:vfdev", &syncParams,
                                 NULL) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create vdpa vf param for json-rpc method '%s'",
                       method);
        goto fail;
    }
    if (SnicVdpaRequest(method, params, &resp) < 0) {
        goto fail;
    }

    if (SnicVdpaCheckError(method, resp) < 0) {
        goto fail;
    }

    if (syncflags == SNIC_RPC_SYNC_VF_NET && !ctl.rpc_ok) {
        VIR_ERROR("Sync net state with vdpa ok but blk failed");
        return -1;
    }

    VIR_WARN("Sync state flags %x with vdpa successfully", syncflags);
    return 0;
fail:
    virReportError(VIR_ERR_INTERNAL_ERROR,
                   "Failed to sync state with vdpa");
    virJSONValueFree(syncParams.params);
    return -1;
}


void
SnicVdpaInit(const char *ip, uint16_t port,
             uint32_t interval, uint32_t countToDeath,
             virObjectEventStatePtr eventState,
             virSnicDevObjListPtr devs)
{
    int ret;

    if (rpcClient) {
        SnicVdpaDeinit();
    }
    snic_devs = devs;
    rpcClient = virJSONRPCClientNew("dpdk-vdpa", ip, port);
    virJSONRPCClientEnableAutoSyncState(rpcClient, SnicRecSyncState, rpcClient);
    ret = virJSONRPCClientEnableHeartbeat(rpcClient,
                                          interval,
                                          countToDeath,
                                          SnicVdpaHandleHeartbeat,
                                          SnicVdpaStateChanged,
                                          NULL);
    if (ret < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR, "Failed to enable heartbeat for rpc client");
        return;
    }

    evState = eventState;
}


void
SnicVdpaDeinit(void)
{
    virJSONRPCClientFree(rpcClient);
}


bool SnicVdpaIsStateOK(void)
{
    return virJSONRPCClientGetState(rpcClient) == VIR_JSONRPC_CLIENT_STATE_OK;
}


virJSONRPCClientPtr
SnicVdpaGetRpcClient(void)
{
    return rpcClient;
}


int
SnicVdpaAddVF(const char *path, const char *bdf,
              const char *dom, const char *clnt_id)
{
    const char *method = "vf";
    virJSONValuePtr params = NULL;
    g_autoptr(virJSONRPCResponse) resp = NULL;

    if (virJSONValueObjectCreate(&params,
                                 "s:action", method,
                                 "b:add", true,
                                 "s:vfdev", bdf,
                                 "s:socket_file", path,
                                 "s:dom", dom ?: "",
                                 "s:clnt", clnt_id ?: "",
                                 NULL) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create parameters for json-rpc method '%s'",
                       method);
        return -1;
    }

    if (SnicVdpaRequest(method, params, &resp) < 0) {
        return -1;
    }

    if (SnicVdpaCheckError(method, resp) < 0) {
        return -1;
    }

    return 0;
}


int
SnicVdpaDelVF(const char *path, const char *bdf,
              const char *dom, const char *clnt_id)
{
    const char *method = "vf";
    virJSONValuePtr params = NULL;
    g_autoptr(virJSONRPCResponse) resp = NULL;

    if (virJSONValueObjectCreate(&params,
                                 "s:action", method,
                                 "b:remove", true,
                                 "s:vfdev", bdf,
                                 "s:socket_file", path ?: "",
                                 "s:dom", dom ?: "",
                                 "s:clnt", clnt_id ?: "",
                                 NULL) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create parameters for json-rpc method '%s'",
                       method);
        return -1;
    }

    if (SnicVdpaRequest(method, params, &resp) < 0) {
        return -1;
    }

    if (SnicVdpaCheckError(method, resp) < 0) {
        return -1;
    }

    return 0;
}


static int
SnicVdpaQueryVF(const char *pfaddr,
                virSNICDevQueryListPtr queryList,
                virSnicDeviceTyper type)
{
    const char *method = "vf";
    virJSONValuePtr params = NULL;
    g_autoptr(virJSONRPCResponse) resp = NULL;
    virSNICDevQueryItemPtr queryItem;
    virJSONValuePtr jdevices;
    virJSONValuePtr jitem;
    int ndevices;
    const char *s;
    int i;

    VIR_INFO("Start querying vfs of pf %s from vdpa", pfaddr);
    if (virJSONValueObjectCreate(&params,
                                 "s:action", method,
                                 "b:list", true,
                                 "s:mgmtpf", pfaddr,
                                 NULL) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create parameters for json-rpc method '%s'",
                       method);
        return -1;
    }

    if (SnicVdpaRequest(method, params, &resp) < 0) {
        return -1;
    }

    if (resp->code) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to query vf list from vdpa: json rpc internal error: %s",
                       resp->u.error->message);
        return -1;
    }

    jdevices = virJSONValueObjectGetArray(resp->u.result, "devices");
    if (!jdevices) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "No vf found for pf  %s from vdpa", pfaddr);
        return 0;
    }
    ndevices = virJSONValueArraySize(jdevices);
    for (i = 0; i < ndevices; i++) {
        jitem = virJSONValueArrayGet(jdevices, i);
        queryItem = g_new0(virSNICDevQueryItem, 1);

        s = virJSONValueObjectGetString(jitem, "vf");
        virPCIDeviceAddressParse((char *)s, &queryItem->vf_addr);
        queryItem->dev_type = type;
        queryItem->status = VIR_SNIC_DEV_STATUS_NORMAL;
        queryItem->unix_path = g_strdup(virJSONValueObjectGetString(jitem, "socket_file"));
        queryList->items[queryList->nitems++] = queryItem;
        VIR_INFO("Got VF %s, socket_file %s", s, queryItem->unix_path);
    }
    VIR_INFO("Found %d vfs of PF %s from vdpa", ndevices, pfaddr);
    return 0;
}


virSNICDevQueryListPtr
SnicVdpaQuery(void)
{
    virSnicDeviceTypePtr conf;
    virSNICDevQueryListPtr queryList;
    char *bdfStr = NULL;
    int i;

    VIR_INFO("Start querying vfs from vdpa");
    queryList = g_new0(virSNICDevQueryList, 1);
    queryList->items = g_new0(virSNICDevQueryItemPtr, SNIC_MAX_VFS);

    conf = virSnicGetDeviceType(SNIC_DEVICE_TYPE_NET);
    for (i = 0; i < conf->pf_num; i++) {
        bdfStr = virPCIDeviceAddressAsString(&conf->pf_addrs[i]);
        if (SnicVdpaQueryVF(bdfStr, queryList, SNIC_DEVICE_TYPE_NET) < 0) {
            goto fail;
        }
        VIR_FREE(bdfStr);
    }

    conf = virSnicGetDeviceType(SNIC_DEVICE_TYPE_BLK);
    for (i = 0; i < conf->pf_num; i++) {
        bdfStr = virPCIDeviceAddressAsString(&conf->pf_addrs[i]);
        if (SnicVdpaQueryVF(bdfStr, queryList, SNIC_DEVICE_TYPE_BLK) < 0) {
            goto fail;
        }
        VIR_FREE(bdfStr);
    }
    VIR_INFO("Total number of VF in vdpa: %zu", queryList->nitems);
    return queryList;
fail:
    VIR_FREE(bdfStr);
    virSNICDevQueryListFree(queryList);
    return NULL;
}
