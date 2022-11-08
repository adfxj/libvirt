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
static bool connected = false;
static uint32_t hbInterval;
static uint32_t hbCountToDeath;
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
SnicAgentHeartbeatStart(void)
{
    int ret = -1;

    ret = virSnicHeartbeatStart(rpcClient->heartbeat);
    if (ret < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR, "Snic agent {ip:%s, port:%s} heartbeat start failed", 
                       rpcClient->ip,
                       rpcClient->port);
    }
    return ret;
}

static int
SnicAgentHeartbeatStop(virSnicHeartbeatPtr hb)
{
    if (!hb) {
        return 0;
    }

    virSnicHeartbeatStop(hb);

    virObjectLock(hb);
    if (connected) {
        virObjectEventPtr event = SnicAgentEventNew(VIR_SNIC_AGENT_TYPE_DISCONNECTED,
                                                    rpcClient->ip,
                                                    rpcClient->port);
        if (event) {
            // virObjectEventStateQueue(evState, event);
            connected = false;
            VIR_INFO("Snic agent {ip:%s, port:%s} disconnected event", rpcClient->ip, rpcClient->port);
        } else {
            virReportError(VIR_ERR_INTERNAL_ERROR,
                           "Failed to create snic agent event");
        }
    }
    virObjectUnlock(hb);
    return 0;
}

static int
SnicAgentHeartbeatSendCb(void *client, virJSONValuePtr params)
{
    virJSONRPCClientPtr jsonClient = (virJSONRPCClientPtr)client;
    virSnicHeartbeatPtr hb = jsonClient->heartbeat;
    g_autoptr(virJSONRPCResponse) resp = NULL;
    const char *uuid = NULL;

    VIR_DEBUG("Send heartbeat request to snic agent {ip:%s, port:%s}", jsonClient->ip, jsonClient->port);

    if (SnicAgentRequest(METHOD_SNIC_AGENT_HEARTBEAT, params, &resp) < 0) {
        return -1;
    }

    if (SnicAgentCheckError(METHOD_SNIC_AGENT_HEARTBEAT, resp) < 0) {
        return -1;
    }

    uuid = virJSONValueObjectGetString(resp->u.result, "uuid");
    if ((uuid != NULL) && (strcmp(rpcServerUUID, uuid) != 0)) {
        VIR_INFO("Snic agent service restarted, uuid:{%s}, start to sync SNIC VF data", uuid);
        // todo sync
        strcpy(rpcServerUUID, uuid);
    }

    virObjectLock(hb);
    hb->countToDeath = hb->count;
    if (!connected) {
        virObjectEventPtr event = SnicAgentEventNew(VIR_SNIC_AGENT_TYPE_CONNECTED,
                                                    jsonClient->ip,
                                                    jsonClient->port);
        if (event) {
            // virObjectEventStateQueue(evState, event);
            connected = true;
            VIR_INFO("Snic agent {ip:%s, port:%s} connected event", jsonClient->ip, jsonClient->port);
        } else {
            virReportError(VIR_ERR_INTERNAL_ERROR,
                           "Failed to create snic agent event");
        }
    }
    virObjectUnlock(hb);
    return 0;
}

static void
SnicAgentHeartbeatDeadCb(void *client)
{
    SnicAgentHeartbeatStop(((virJSONRPCClientPtr)client)->heartbeat);
    return;
}

static int
SnicAgentHeartbeatRegister(void)
{
    virSnicHeartbeatPtr hb = NULL;

    if (!(hb = virSnicHeartbeatNew(hbInterval, hbCountToDeath, rpcClient, 
                                   METHOD_SNIC_AGENT_HEARTBEAT,
                                   SnicAgentHeartbeatSendCb, 
                                   SnicAgentHeartbeatDeadCb, 
                                   virObjectFreeCallback))) {
        virReportError(VIR_ERR_INTERNAL_ERROR, "Register heartbeat failed for client:{%p}", rpcClient);
        return -1;
    }
    virObjectRef(rpcClient);
    rpcClient->heartbeat = hb;
    return 0;
}

void
SnicAgentInit(const char *ip, uint16_t port, uint32_t interval, uint32_t countToDeath, virObjectEventStatePtr eventState)
{
    if (rpcClient) {
        SnicAgentDeinit();
    }
    rpcClient = virJSONRPCClientNew(ip, port);

    evState = eventState;
    hbInterval = interval;
    hbCountToDeath = countToDeath;
    SnicAgentHeartbeatRegister();
    SnicAgentHeartbeatStart();
}


void
SnicAgentDeinit(void)
{
    SnicAgentHeartbeatStop(rpcClient->heartbeat);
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
