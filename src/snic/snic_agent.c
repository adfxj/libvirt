/*
 * snic_agent.c: a proxy for snic-agent running on soc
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

#include "snic_agent.h"
#include "viralloc.h"
#include "virlog.h"
#include "virjson.h"
#include "snic_heartbeat.h"
#include "snic_event.h"
#include "snic_recovery.h"

#define VIR_FROM_THIS VIR_FROM_SNIC_AGENT
#define METHOD_SNIC_AGENT_HEARTBEAT "HeartBeatVirt"

VIR_LOG_INIT("snic.snic_agent");

static virJSONRPCClientPtr rpcClient;
static virObjectEventStatePtr evState;
static char rpcServerUUID[1024];
static virSnicDevObjListPtr bf2_snic_devs;

static virJSONValuePtr
SnicAgentCreateInterfaceParams(virSNICNetDefPtr config);
static virJSONValuePtr
SnicAgentCreateVolumeParams(virSNICDiskDefPtr config);


static int
SnicAgentRequestTimeout(const char *method,
                        virJSONValuePtr params,
                        int timeout,
                        virJSONRPCResponsePtr *resp)
{
    if (!rpcClient) {
        virJSONValueFree(params);
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Snic agent unavailable, please initialize it at first");
        return -1;
    }
    return virJSONRPCClientCallMethod(rpcClient, method, params, timeout, resp);
}


static int
SnicAgentRequest(const char *method,
                 virJSONValuePtr params,
                 virJSONRPCResponsePtr *resp)
{
    return SnicAgentRequestTimeout(method, params, -1, resp);
}


static virJSONValuePtr
SnicAgentGetResponseData(virJSONRPCResponsePtr resp)
{
    return virJSONValueObjectGetObject(resp->u.result, "data");
}

static int
SnicAgentCheckError(const char *method, virJSONRPCResponsePtr resp)
{
    const char *status;

    if (resp->code) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "rpc method '%s' failed: json rpc internal error: %s",
                       method, resp->u.error->message);
        return -1;
    }

    status = virJSONValueObjectGetString(resp->u.result, "status");
    if (STRNEQ_NULLABLE(status, "OK")) {
        const char *message = virJSONValueObjectGetString(resp->u.result,
                                                          "message");
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "rpc method '%s' failed: %s",
                       method, message ? message: "Unknown error");
        return -1;
    }

    return 0;
}

static int
SnicAgentHandleHeartbeat(void *opaque G_GNUC_UNUSED)
{
    g_autoptr(virJSONRPCResponse) resp = NULL;
    virJSONValuePtr jdata = NULL;
    const char *uuid = NULL;
    virJSONValuePtr params = NULL;

    VIR_DEBUG("Send heartbeat request to snic agent {ip:%s, port:%s}",
              rpcClient->ip, rpcClient->port);

    if (virJSONValueObjectCreate(&params,
                                 "s:action", METHOD_SNIC_AGENT_HEARTBEAT,
                                 NULL) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create parameters for method '%s'",
                       METHOD_SNIC_AGENT_HEARTBEAT);
        return -1;
    }

    if (SnicAgentRequest(METHOD_SNIC_AGENT_HEARTBEAT, params, &resp) < 0) {
        return -1;
    }

    if (SnicAgentCheckError(METHOD_SNIC_AGENT_HEARTBEAT, resp) < 0) {
        return -1;
    }

    jdata = virJSONValueObjectGetObject(resp->u.result, "data");
    if (!jdata) {
        VIR_WARN("Invalid response from %s method", METHOD_SNIC_AGENT_HEARTBEAT);
        return -1;
    }
    uuid = virJSONValueObjectGetString(jdata, "sid");
    if (!uuid || !uuid[0]) {
        VIR_WARN("Snic agent doesn't provide service id");
        return -1;
    }
    if (strcmp(rpcServerUUID, uuid)) {
        VIR_INFO("snic-agent service restarted, '%s' ->  '%s",
                 rpcServerUUID, uuid);
        snprintf(rpcServerUUID, sizeof(rpcServerUUID), "%s", uuid);
        return 1;
    }

    return 0;
}

static void
SnicAgentStateChanged(void *apaque G_GNUC_UNUSED, bool isDead)
{
    virObjectEventPtr event;

    event = SnicAgentEventNew(isDead ? VIR_SNIC_AGENT_EVENT_TYPE_DISCONNECTED: VIR_SNIC_AGENT_EVENT_TYPE_CONNECTED,
                              rpcClient->ip,
                              rpcClient->port);
    if (event) {
        virObjectEventStateQueue(evState, event);
        VIR_INFO("Snic agent {ip:%s, port:%s} %s event",
                 rpcClient->ip, rpcClient->port,
                 isDead ? "disconnected": "connected");
    } else {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create snic agent event");
    }
}

typedef struct SnicAgentSyncStateParams {
    virJSONValuePtr interfaces;
    virJSONValuePtr volumes;
} SnicAgentSyncStateParams;

static int
SnicAgentIterateSnicDevs(virSnicDevObjPtr snicdev,
                         void *apaque)
{
    SnicAgentSyncStateParams *syncParams = apaque;
    g_autoptr(virJSONValue) interface = NULL;
    g_autoptr(virJSONValue) volume = NULL;

    if (snicdev->dev_type == SNIC_DEVICE_TYPE_NET) {
        interface = SnicAgentCreateInterfaceParams(snicdev->u.def);
        if (virJSONValueArrayAppend(syncParams->interfaces, interface) < 0) {
            VIR_WARN("Failed to create snic interface parameters for port name '%s'",
                     snicdev->u.def->port_name);
            return -1;
        }
        interface = NULL;
    } else {
        volume = SnicAgentCreateVolumeParams(snicdev->u.diskdef);
        if (virJSONValueArrayAppend(syncParams->volumes, volume) < 0) {
            VIR_WARN("Failed to create volume parameters attachment id'%s'",
                    snicdev->u.diskdef->attachmentid);
            return -1;
        }
        volume = NULL;
    }
    return 0;
}


/*
 * Return 0 if sync successfully, otherwise -1
 */
int
SnicAgentSyncState(void *opaque)
{
    int syncflags = SNIC_RPC_SYNC_VF_ALL;
    SnicAgentSyncCtl *ctl = opaque;
    const char *method = "SyncSmartNICVirt";
    SnicAgentSyncStateParams syncParams = { 0 };
    virJSONValuePtr params = NULL;
    g_autoptr(virJSONRPCResponse) resp = NULL;

    if (!bf2_snic_devs) {
        return 0;
    }

    if (ctl) {
        syncflags = ctl->flags & SNIC_RPC_SYNC_VF_MASK;
    }

    VIR_WARN("Start synchronizing state with snic-agent flags %x", syncflags);
    syncParams.interfaces = virJSONValueNewArray();
    syncParams.volumes = virJSONValueNewArray();
    virSnicDevObjListForEach(bf2_snic_devs,
                             SnicAgentIterateSnicDevs,
                             &syncParams);

    if (virJSONValueObjectCreate(&params,
                                 "s:action", method,
                                 "u:flags", syncflags,
                                 "a:interfaces", &syncParams.interfaces,
                                 "a:volumes", &syncParams.volumes,
                                 NULL) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create parameters for json-rpc method '%s'",
                       method);
        goto fail;
    }
    if (SnicAgentRequest(method, params, &resp) < 0) {
        goto fail;
    }

    if (ctl && !resp->code) {
        ctl->rpc_ok = 1;
    }

    if (SnicAgentCheckError(method, resp) < 0) {
        goto fail;
    }
    /**
     * FIXME: Parse sync_state:
     */
    VIR_WARN("Sync state with snic-agent successfully");
    return 0;
fail:
    virReportError(VIR_ERR_INTERNAL_ERROR,
                  "Failed to sync state with snic-agent");
    virJSONValueFree(syncParams.interfaces);
    virJSONValueFree(syncParams.volumes);
    return -1;
}


int
SnicAgentSyncState2(virSnicDataPtr snicData)
{
    const char *method = "SyncSmartNICStateVirt";
    virJSONValuePtr params = NULL;
    g_autoptr(virJSONValue) pfConfig = NULL;
    g_autoptr(virJSONRPCResponse) resp = NULL;
    int totalBlkVfs = 0;
    int totalNetVfs = 0;
    int i;

    for (i = 0; i < snicData->num_pfs; i++) {
        if (snicData->pfs[i]->type == SNIC_DEVICE_TYPE_NET) {
            totalNetVfs += snicData->pfs[i]->num_virtual_functions;
        } else {
            totalBlkVfs += snicData->pfs[i]->num_virtual_functions;
        }
    }
    if (totalNetVfs == 0 || totalBlkVfs == 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                      "Failed to sync with snic-agent: snic device is not configured correctly");
        return -1;
    }

    if (virJSONValueObjectCreate(&pfConfig,
                                "p:total_net_num_vf", totalNetVfs,
                                "p:total_blk_num_vf", totalBlkVfs,
                                 NULL) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create pf config for json-rpc method '%s'",
                       method);
        return -1;
    }

    if (virJSONValueObjectCreate(&params,
                                 "s:action", method,
                                 "a:pf_config", &pfConfig,
                                 NULL) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create parameters for json-rpc method '%s'",
                       method);
        return -1;
    }
    pfConfig = NULL;

    if (SnicAgentRequest(method, params, &resp) < 0) {
        return -1;
    }

    if (SnicAgentCheckError(method, resp) < 0) {
        return -1;
    }

    return 0;
}


void
SnicAgentInit(const char *ip, uint16_t port, uint32_t interval, uint32_t countToDeath, virObjectEventStatePtr eventState)
{
    int ret;

    if (rpcClient) {
        SnicAgentDeinit();
    }
    rpcClient = virJSONRPCClientNew("snic-agent", ip, port);
    virJSONRPCClientEnableAutoSyncState(rpcClient, SnicRecSyncState, rpcClient);
    ret = virJSONRPCClientEnableHeartbeat(rpcClient,
                                          interval,
                                          countToDeath,
                                          SnicAgentHandleHeartbeat,
                                          SnicAgentStateChanged,
                                          NULL);
    if (ret < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR, "Failed to enable heartbeat for rpc client");
        return;
    }

    evState = eventState;
    return;
}


void
SnicAgentDeinit(void)
{
    virJSONRPCClientFree(rpcClient);
}


bool SnicAgentIsStateOK(void)
{
    return virJSONRPCClientGetState(rpcClient) == VIR_JSONRPC_CLIENT_STATE_OK;
}


virJSONRPCClientPtr
SnicAgentGetRpcClient(void)
{
    return rpcClient;
}


void
SnicAgentSetSnicDevList(virSnicDevObjListPtr snic_devs)
{
    bf2_snic_devs = snic_devs;
}


virJSONValuePtr
SnicAgentCreateInterfaceParams(virSNICNetDefPtr config)
{
    virJSONValuePtr interface = NULL;
    g_autoptr(virJSONValue) feature = NULL;
    g_autofree char *bdf_str = NULL;
    size_t i = 0;

    feature = virJSONValueNewObject();
    for (i = 0; i < config->num_enabled_features; i++) {
        if (virJSONValueObjectAppendString(feature,
                                           config->enabled_features[i],
                                           "on") < 0) {
            return NULL;
        }
    }
    for (i = 0; i < config->num_disabled_features; i++) {
        if (virJSONValueObjectAppendString(feature,
                                           config->disabled_features[i],
                                           "off") < 0) {
            return NULL;
        }
    }

    bdf_str = virPCIDeviceAddressAsString(&(config->vf_addr));
    if (virJSONValueObjectCreate(&interface,
                                 "s:port_uuid", config->port_uuid,
                                 "s:port_name", config->port_name,
                                 "s:mac", config->macaddr,
                                 "p:queue_num", config->queue_num,
                                 "p:queue_size", config->queue_size,
                                 "p:mtu", config->mtu,
                                 "p:vlan_id", config->vlan_id,
                                 "s:vf_bdf", bdf_str,
                                 "a:features", &feature,
                                 NULL) < 0) {
        return NULL;
    }
    feature = NULL;
    return interface;
}


int
SnicAgentAttachUserNetwork(virSNICNetDefPtr config)
{
    const char *method = "AttachSmartNICUserNetworkVirt";
    g_autoptr(virJSONValue) interface = NULL;
    virJSONValuePtr params = NULL;
    g_autoptr(virJSONRPCResponse) resp = NULL;

    interface = SnicAgentCreateInterfaceParams(config);
    if (!interface) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create snic interface parameters for port name '%s'",
                       config->port_name);
        return -1;
    }
    if (virJSONValueObjectCreate(&params,
                                 "s:action", method,
                                 "a:interface", &interface,
                                 NULL) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create parameters for json-rpc method '%s'",
                       method);
        return -1;
    }
    interface = NULL;

    if (SnicAgentRequest(method, params, &resp) < 0) {
        return -1;
    }

    if (SnicAgentCheckError(method, resp) < 0) {
        return -1;
    }

    return 0;
}

int
SnicAgentDetachUserNetwork(const char *port_uuid)
{
    const char *method = "DetachSmartNICUserNetworkVirt";
    virJSONValuePtr params = NULL;
    g_autoptr(virJSONValue) interface = NULL;
    g_autoptr(virJSONRPCResponse) resp = NULL;

    if (virJSONValueObjectCreate(&interface,
                                 "s:port_uuid", port_uuid,
                                 NULL) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create interface parameters for json-rpc method '%s'",
                       method);
        return -1;
    }

    if (virJSONValueObjectCreate(&params,
                                 "s:action", method,
                                 "a:interface", &interface,
                                 NULL) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create parameters for json-rpc method '%s'",
                       method);
        return -1;
    }
    interface = NULL;

    if (SnicAgentRequest(method, params, &resp) < 0) {
        return -1;
    }

    if (SnicAgentCheckError(method, resp) < 0) {
        return -1;
    }

    return  0;
}


static virJSONValuePtr
SnicAgentCreateVolumeJSON(virSNICDiskDefPtr config)
{
    virJSONValuePtr volume = NULL;

    if (virJSONValueObjectCreate(&volume,
                                 "s:volume_uuid", config->attachmentid,
                                 "s:attachment_id", config->attachmentid,
                                 "s:pool_name", config->pool_name,
                                 "s:rbd_image_id", config->rbd_name,
                                 "b:encrypted", false,
                                 "s:driver_volume_type", "rbd",
                                 "s:secret_uuid", config->cluster_uuid,
                                 "b:bootable", false,
                                 NULL) < 0) {
        return NULL;
    }
    return volume;
}


virJSONValuePtr
SnicAgentCreateVolumeParams(virSNICDiskDefPtr config)
{
    g_autoptr(virJSONValue) feature = NULL;
    g_autoptr(virJSONValue) volume = NULL;
    g_autoptr(virJSONValue) blkdev = NULL;
    virJSONValuePtr params = NULL;
    g_autofree char *bdf_str = NULL;
    size_t i = 0;

    feature = virJSONValueNewObject();
    for (i = 0; i < config->num_enabled_features; i++) {
        if (virJSONValueObjectAppendString(feature,
                                           config->enabled_features[i],
                                           "on") < 0) {
            return NULL;
        }
    }
    for (i = 0; i < config->num_disabled_features; i++) {
        if (virJSONValueObjectAppendString(feature,
                                           config->disabled_features[i],
                                           "off") < 0) {
            return NULL;
        }
    }

    if (virJSONValueObjectCreate(&blkdev,
                                 "S:serial", config->serial,
                                 "p:queue_num", config->queue_num,
                                 "p:queue_size", config->queue_size,
                                 "a:features", &feature,
                                 NULL) < 0) {
        return NULL;
    }
    feature = NULL;

    volume = SnicAgentCreateVolumeJSON(config);
    if (!volume) {
        return NULL;
    }

    bdf_str = virPCIDeviceAddressAsString(&(config->vf_addr));
    if (virJSONValueObjectCreate(&params,
                                 "a:volume", &volume,
                                 "a:blkdev", &blkdev,
                                 "s:vf_bdf", bdf_str,
                                 NULL) < 0) {
        return NULL;
    }
    blkdev = NULL;
    volume = NULL;

    return params;
}


int
SnicAgentAttachVolume(virSNICDiskDefPtr config)
{
    const char *method = "AttachSmartNICVolumeVirt";
    virJSONValuePtr params = NULL;
    g_autoptr(virJSONRPCResponse) resp = NULL;

    params = SnicAgentCreateVolumeParams(config);
    if (!params) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create volume parameters for json-rpc method '%s'",
                       method);
        return -1;
    }
    virJSONValueObjectAppendString(params, "action", method);
    if (SnicAgentRequest(method, params, &resp) < 0) {
        return -1;
    }

    if (SnicAgentCheckError(method, resp) < 0) {
        return -1;
    }

    return 0;
}


int
SnicAgentDetachVolume(const char *bdfstr, const char *attachmentid)
{
    const char *method = "DetachSmartNICVolumeVirt";
    g_autoptr(virJSONValue) volume = NULL;
    virJSONValuePtr params = NULL;
    g_autoptr(virJSONRPCResponse) resp = NULL;

    if (virJSONValueObjectCreate(&volume,
                                 "s:attachment_id", attachmentid,
                                 "s:vf_bdf", bdfstr,
                                 NULL) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create volume parameters for method '%s'",
                       method);
        return -1;
    }

    if (virJSONValueObjectCreate(&params,
                                 "s:action", method,
                                 "a:volume", &volume,
                                 NULL) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create parameters for json-rpc method '%s'",
                       method);
        return -1;
    }
    volume = NULL;

    if (SnicAgentRequest(method, params, &resp) < 0) {
        return -1;
    }

    if (SnicAgentCheckError(method, resp) < 0) {
        return -1;
    }

    return 0;
}


int
SnicAgentResizeVolume(virSNICDiskDefPtr config, unsigned long long new_size)
{
    const char *method = "ResizeSmartNICVolumeVirt";
    g_autoptr(virJSONValue) volume = NULL;
    virJSONValuePtr params = NULL;
    g_autoptr(virJSONRPCResponse) resp = NULL;

    volume = SnicAgentCreateVolumeJSON(config);
    if (!volume) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create volume parameters for json-rpc method '%s'",
                       method);
        return -1;
    }

    if (virJSONValueObjectAppendNumberUlong(volume, "new_size", new_size) < 0) {
            return -1;
    }

    if (virJSONValueObjectCreate(&params,
                                 "s:action", method,
                                 "a:volume", &volume,
                                 NULL) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create parameters for json-rpc method '%s'",
                       method);
        return -1;
    }
    volume = NULL;

    if (SnicAgentRequest(method, params, &resp) < 0) {
        return -1;
    }

    if (SnicAgentCheckError(method, resp) < 0) {
        return -1;
    }

    return 0;
}


virSNICDevQueryListPtr
SnicAgentQuery(void)
{
    const char *method = "QuerySmartNICDevsVirt";
    virJSONValuePtr params = NULL;
    g_autoptr(virJSONRPCResponse) resp = NULL;
    virJSONValuePtr jdata;
    virJSONValuePtr jinterfaces;
    virJSONValuePtr jvolumes;
    virJSONValuePtr jitem;
    virSNICDevQueryListPtr queryList;
    virSNICDevQueryItemPtr queryItem;
    const char *s;
    const char *bdfStr;
    size_t ninterfaces, nvolumes;
    size_t i;


    VIR_INFO("Start querying all vfs from snic-agent");
    if (virJSONValueObjectCreate(&params,
                                 "s:action", method,
                                 NULL) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create parameters for json-rpc method '%s'",
                       method);
        return NULL;
    }

    if (SnicAgentRequest(method, params, &resp) < 0) {
        return NULL;
    }

    if (SnicAgentCheckError(method, resp) < 0) {
        return NULL;
    }
    jdata = SnicAgentGetResponseData(resp);
    jinterfaces = virJSONValueObjectGetArray(jdata, "interfaces");
    jvolumes = virJSONValueObjectGetArray(jdata, "volumes");
    if (!jinterfaces || !jvolumes) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Invalid response of method '%s'",
                       method);
        return NULL;
    }
    ninterfaces = virJSONValueArraySize(jinterfaces);
    nvolumes = virJSONValueArraySize(jvolumes);
    queryList = g_new0(virSNICDevQueryList, 1);
    queryList->items = g_new0(virSNICDevQueryItemPtr, ninterfaces + nvolumes);
    for (i = 0; i < ninterfaces; i++) {
        jitem = virJSONValueArrayGet(jinterfaces, i);

        queryItem = g_new0(virSNICDevQueryItem, 1);
        bdfStr = virJSONValueObjectGetString(jitem, "vf_bdf");
        virPCIDeviceAddressParse((char *)bdfStr, &queryItem->vf_addr);

        s = virJSONValueObjectGetString(jitem, "port_uuid");
        snprintf(queryItem->uuid, sizeof(queryItem->uuid), "%s", s);
        virJSONValueObjectGetNumberInt(jitem, "status", &queryItem->status);

        VIR_INFO("Got net vf %s, port_uuid %s, status %d", bdfStr, queryItem->uuid, queryItem->status);
        queryItem->dev_type = SNIC_DEVICE_TYPE_NET;
        queryList->items[queryList->nitems++] = queryItem;
    }
    for (i = 0; i < nvolumes; i++) {
        jitem = virJSONValueArrayGet(jvolumes, i);

        queryItem = g_new0(virSNICDevQueryItem, 1);
        bdfStr = virJSONValueObjectGetString(jitem, "vf_bdf");
        virPCIDeviceAddressParse((char *)bdfStr, &queryItem->vf_addr);

        s = virJSONValueObjectGetString(jitem, "attachment_id");
        snprintf(queryItem->uuid, sizeof(queryItem->uuid), "%s", s);
        virJSONValueObjectGetNumberInt(jitem, "status", &queryItem->status);
        VIR_INFO("Got blk vf %s, attachment_id %s, status %d", bdfStr, queryItem->uuid, queryItem->status);

        queryItem->dev_type = SNIC_DEVICE_TYPE_BLK;
        queryList->items[queryList->nitems++] = queryItem;
    }
    VIR_INFO("Total number of vfs: %zu", queryList->nitems);
    return queryList;
}
