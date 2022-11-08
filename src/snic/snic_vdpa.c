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
#include "jsonrpc_client.h"
#include "snic_heartbeat.h"
#include "snic_event.h"

#define VIR_FROM_THIS VIR_FROM_SNIC_AGENT
#define METHOD_SNIC_AGENT_HEARTBEAT "HeartBeatVirt"

VIR_LOG_INIT("snic.snic_vdpa");

static virJSONRPCClientPtr rpcClient;
static virObjectEventStatePtr evState;
static bool connected;
static uint32_t hbInterval;
static uint32_t hbCountToDeath;
static char rpcServerUUID[1024];

static int
SnicVdpaRequest(const char *method,
                 virJSONValuePtr params,
                 virJSONRPCResponsePtr *resp)
{
    if (!rpcClient) {
        virJSONValueFree(params);
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Snic vdpa unavailable, please start dpdk-vdpa service first");
        return -1;
    }
    return virJSONRPCClientCallMethod(rpcClient, method, params, resp);
}


static int
SnicVdpaCheckError(const char *method, virJSONRPCResponsePtr resp)
{
    const char *status;

    if (resp->code) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "vdpa rpc method '%s' failed: json rpc internal error: %s",
                       method, resp->u.error->message);
        return -1;
    }

    status = virJSONValueObjectGetString(resp->u.result, "status");
    if (STRNEQ_NULLABLE(status, "OK")) {
        const char *message = virJSONValueObjectGetString(resp->u.result,
                                                          "message");
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "vdpa rpc method '%s' failed: %s",
                       method, message ? message : "Unknown error");
        return -1;
    }

    return 0;
}

static int
SnicVdpaHeartbeatStart(void)
{
    int ret = -1;

    ret = virSnicHeartbeatStart(rpcClient->heartbeat);
    if (ret < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR, "Snic vdpa {ip:%s, port:%s} heartbeat start failed",
                       rpcClient->ip,
                       rpcClient->port);
    }
    return ret;
}

static int
SnicVdpaHeartbeatStop(virSnicHeartbeatPtr hb)
{
    if (!hb) {
        return 0;
    }

    virSnicHeartbeatStop(hb);

    virObjectLock(hb);
    if (connected) {
        virObjectEventPtr event = SnicVdpaEventNew(VIR_SNIC_AGENT_TYPE_DISCONNECTED,
                                                   rpcClient->ip,
                                                   rpcClient->port);
        if (event) {
            // virObjectEventStateQueue(evState, event);
            connected = false;
            VIR_INFO("Snic vdpa {ip:%s, port:%s} disconnected event", rpcClient->ip, rpcClient->port);
        } else {
            virReportError(VIR_ERR_INTERNAL_ERROR,
                           "Failed to create snic vdpa event");
        }
    }
    virObjectUnlock(hb);
    return 0;
}

static int
SnicVdpaHeartbeatSendCb(void *client, virJSONValuePtr params)
{
    virJSONRPCClientPtr jsonClient = (virJSONRPCClientPtr)client;
    virSnicHeartbeatPtr hb = jsonClient->heartbeat;
    g_autoptr(virJSONRPCResponse) resp = NULL;
    const char *uuid = NULL;

    VIR_DEBUG("Send heartbeat request to snic vdpa {ip:%s, port:%s}", jsonClient->ip, jsonClient->port);

    if (SnicVdpaRequest(METHOD_SNIC_AGENT_HEARTBEAT, params, &resp) < 0) {
        return -1;
    }

    if (SnicVdpaCheckError(METHOD_SNIC_AGENT_HEARTBEAT, resp) < 0) {
        return -1;
    }

    uuid = virJSONValueObjectGetString(resp->u.result, "uuid");
    if ((uuid != NULL) && (strcmp(rpcServerUUID, uuid) != 0)) {
        VIR_INFO("Snic vdpa service restarted, uuid:{%s}, start to sync SNIC VF data", uuid);
        // todo sync
        strcpy(rpcServerUUID, uuid);
    }

    virObjectLock(hb);
    hb->countToDeath = hb->count;
    if (!connected) {
        virObjectEventPtr event = SnicVdpaEventNew(VIR_SNIC_AGENT_TYPE_CONNECTED,
                                                    jsonClient->ip,
                                                    jsonClient->port);
        if (event) {
            // virObjectEventStateQueue(evState, event);
            connected = true;
            VIR_INFO("Snic vdpa {ip:%s, port:%s} connected event", jsonClient->ip, jsonClient->port);
        } else {
            virReportError(VIR_ERR_INTERNAL_ERROR,
                           "Failed to create snic vdpa event");
        }
    }
    virObjectUnlock(hb);
    return 0;
}

static void
SnicVdpaHeartbeatDeadCb(void *client)
{
    SnicVdpaHeartbeatStop(((virJSONRPCClientPtr)client)->heartbeat);
    return;
}

static int
SnicVdpaHeartbeatRegister(void)
{
    virSnicHeartbeatPtr hb = NULL;

    if (!(hb = virSnicHeartbeatNew(hbInterval, hbCountToDeath, rpcClient,
                                   METHOD_SNIC_AGENT_HEARTBEAT,
                                   SnicVdpaHeartbeatSendCb,
                                   SnicVdpaHeartbeatDeadCb,
                                   virObjectFreeCallback))) {
        virReportError(VIR_ERR_INTERNAL_ERROR, "Register heartbeat failed for client:{%p}", rpcClient);
        return -1;
    }
    virObjectRef(rpcClient);
    rpcClient->heartbeat = hb;
    return 0;
}

void
SnicVdpaInit(const char *ip, uint16_t port, uint32_t interval, uint32_t countToDeath, virObjectEventStatePtr eventState)
{
    if (rpcClient) {
        SnicVdpaDeinit();
    }
    rpcClient = virJSONRPCClientNew(ip, port);

    evState = eventState;
    hbInterval = interval;
    hbCountToDeath = countToDeath;
    SnicVdpaHeartbeatRegister();
    SnicVdpaHeartbeatStart();
}


void
SnicVdpaDeinit(void)
{
    SnicVdpaHeartbeatStop(rpcClient->heartbeat);
    virJSONRPCClientFree(rpcClient);
}


int
SnicVdpaAddVF(const char *path, const char *bdf)
{
    const char *method = "vf";
    virJSONValuePtr params = NULL;
    g_autoptr(virJSONRPCResponse) resp = NULL;

    if (virJSONValueObjectCreate(&params,
                                 "s:action", method,
                                 "b:add", true,
                                 "s:vfdev", bdf,
                                 "s:socket_file", path,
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
SnicVdpaDelVF(const char *bdf)
{
    const char *method = "vf";
    virJSONValuePtr params = NULL;
    g_autoptr(virJSONRPCResponse) resp = NULL;

    if (virJSONValueObjectCreate(&params,
                                 "s:action", method,
                                 "b:remove", true,
                                 "s:vfdev", bdf,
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
