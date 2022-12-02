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
#include "jsonrpc_client.h"
#include "snic_heartbeat.h"
#include "snic_event.h"

#define VIR_FROM_THIS VIR_FROM_SNIC_AGENT
#define METHOD_SNIC_AGENT_HEARTBEAT "HeartBeatVirt"

VIR_LOG_INIT("snic.snic_agent");

static virJSONRPCClientPtr rpcClient;
static virObjectEventStatePtr evState;
static char rpcServerUUID[1024];

static int
SnicAgentRequest(const char *method,
                 virJSONValuePtr params,
                 virJSONRPCResponsePtr *resp)
{
    if (!rpcClient) {
        virJSONValueFree(params);
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Snic agent unavailable, please initialize it at first");
        return -1;
    }
    return virJSONRPCClientCallMethod(rpcClient, method, params, resp);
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

    uuid = virJSONValueObjectGetString(resp->u.result, "uuid");
    if ((uuid != NULL) && (strcmp(rpcServerUUID, uuid) != 0)) {
        VIR_INFO("Snic agent service restarted, uuid:{%s}, start to sync SNIC data", uuid);
        strcpy(rpcServerUUID, uuid);
        virJSONRPCClientSyncStateAsync(rpcClient);
    }

    return 0;
}

static void
SnicAgentStateChanged(void *apaque G_GNUC_UNUSED, bool isDead)
{
    virObjectEventPtr event;

    event = SnicAgentEventNew(isDead ? VIR_SNIC_AGENT_TYPE_DISCONNECTED: VIR_SNIC_AGENT_TYPE_CONNECTED,
                              rpcClient->ip,
                              rpcClient->port);
    if (event) {
        // virObjectEventStateQueue(evState, event);
        VIR_INFO("Snic agent {ip:%s, port:%s} %s event",
                 rpcClient->ip, rpcClient->port,
                 isDead ? "disconnected": "connected");
    } else {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create snic agent event");
    }
}


/*
 * Return 0 if sync successfully, otherwise -1
 */
static int
SnicAgentSyncState(void *apaque G_GNUC_UNUSED)
{
    /*
     * TODO 1. get all active snicdevobj from snicdevobjlist
     *      2. construct rpc api and send to snic agent service
     */
    return 0;
}

void
SnicAgentInit(const char *ip, uint16_t port, uint32_t interval, uint32_t countToDeath, virObjectEventStatePtr eventState)
{
    int ret;

    if (rpcClient) {
        SnicAgentDeinit();
    }
    rpcClient = virJSONRPCClientNew(ip, port);
    virJSONRPCClientEnableAutoSyncState(rpcClient, SnicAgentSyncState, NULL);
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

int
SnicAgentAttachUserNetwork(virSNICNetDefPtr config)
{
    const char *method = "AttachSmartNICUserNetworkVirt";
    g_autoptr(virJSONValue) feature = NULL;
    g_autoptr(virJSONValue) interface = NULL;
    virJSONValuePtr params = NULL;
    g_autoptr(virJSONRPCResponse) resp = NULL;
    g_autofree char *bdf_str = NULL;
    size_t i = 0;

    feature = virJSONValueNewObject();
    for (i = 0; i < config->num_enabled_features; i++) {
        if (virJSONValueObjectAppendString(feature,
                                           config->enabled_features[i],
                                           "on") < 0) {
            virReportError(VIR_ERR_INTERNAL_ERROR,
                           "Failed to add enabled features to feature list");
            return -1;
        }
    }
    for (i = 0; i < config->num_disabled_features; i++) {
        if (virJSONValueObjectAppendString(feature,
                                           config->disabled_features[i],
                                           "off") < 0) {
            virReportError(VIR_ERR_INTERNAL_ERROR,
                           "Failed to add disabled features to feature list");
            return -1;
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
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create interface parameters for json-rpc method '%s'",
                       method);
        return -1;
    }
    feature = NULL;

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
SnicAgentDetachUserNetwork(const char *port_uuid,
                           const char *port_name,
                           const char *mac)
{
    const char *method = "DetachSmartNICUserNetworkVirt";
    virJSONValuePtr params = NULL;
    g_autoptr(virJSONValue) interface = NULL;
    g_autoptr(virJSONRPCResponse) resp = NULL;

    if (virJSONValueObjectCreate(&interface,
                                 "s:port_uuid", port_uuid,
                                 "s:port_name", port_name,
                                 "s:mac", mac,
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
                                 "b:encrypted", config->encrypted,
                                 "s:driver_volume_type", config->driver_volume_type,
                                 "s:secret_uuid", config->secret_uuid,
                                 "b:bootable", config->bootable,
                                 NULL) < 0) {
        return NULL;
    }
    return volume;
}


int
SnicAgentAttachVolume(virSNICDiskDefPtr config)
{
    const char *method = "AttachSmartNICVolumeVirt";
    g_autoptr(virJSONValue) feature = NULL;
    g_autoptr(virJSONValue) volume = NULL;
    g_autoptr(virJSONValue) blkdev = NULL;
    virJSONValuePtr params = NULL;
    g_autoptr(virJSONRPCResponse) resp = NULL;
    g_autofree char *bdf_str = NULL;
    size_t i = 0;

    feature = virJSONValueNewObject();
    for (i = 0; i < config->num_enabled_features; i++) {
        if (virJSONValueObjectAppendString(feature,
                                           config->enabled_features[i],
                                           "on") < 0) {
            virReportError(VIR_ERR_INTERNAL_ERROR,
                           "Failed to add enabled features to feature list");
            return -1;
        }
    }
    for (i = 0; i < config->num_disabled_features; i++) {
        if (virJSONValueObjectAppendString(feature,
                                           config->disabled_features[i],
                                           "off") < 0) {
            virReportError(VIR_ERR_INTERNAL_ERROR,
                           "Failed to add disabled features to feature list");
            return -1;
        }
    }

    if (virJSONValueObjectCreate(&blkdev,
                                 "p:queue_num", config->queue_num,
                                 "p:queue_size", config->queue_size,
                                 "a:features", &feature,
                                 NULL) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create blkdev parameters for json-rpc method '%s'",
                       method);
        return -1;
    }
    feature = NULL;

    volume = SnicAgentCreateVolumeJSON(config);
    if (!volume) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create volume parameters for json-rpc method '%s'",
                       method);
        return -1;
    }

    bdf_str = virPCIDeviceAddressAsString(&(config->vf_addr));
    if (virJSONValueObjectCreate(&params,
                                 "s:action", method,
                                 "a:volume", &volume,
                                 "a:blkdev", &blkdev,
                                 "s:vf_bdf", bdf_str,
                                 NULL) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create parameters for json-rpc method '%s'",
                       method);
        return -1;
    }
    blkdev = NULL;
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
SnicAgentDetachVolume(virSNICDiskDefPtr config)
{
    const char *method = "DetachSmartNICVolumeVirt";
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
