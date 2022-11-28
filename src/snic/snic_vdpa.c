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

#define VIR_FROM_THIS VIR_FROM_SNIC
#define METHOD_SNIC_VDPA_HEARTBEAT "HeartBeatVirt"

VIR_LOG_INIT("snic.snic_vdpa");

static virJSONRPCClientPtr rpcClient;
static virObjectEventStatePtr evState;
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

    if (SnicVdpaRequest(METHOD_SNIC_VDPA_HEARTBEAT, params, &resp) < 0) {
        return -1;
    }

    if (SnicVdpaCheckError(METHOD_SNIC_VDPA_HEARTBEAT, resp) < 0) {
        return -1;
    }

    uuid = virJSONValueObjectGetString(resp->u.result, "uuid");
    if ((uuid != NULL) && (strcmp(rpcServerUUID, uuid) != 0)) {
        VIR_INFO("Snic vdpa service restarted, uuid:{%s}, start to sync SNIC VF data", uuid);
        strcpy(rpcServerUUID, uuid);
        virJSONRPCClientSyncStateAsync(rpcClient);
    }

    return 0;
}


static void
SnicVdpaStateChanged(void *apaque G_GNUC_UNUSED,
                     bool isDead)
{
    virObjectEventPtr event;

    event = SnicVdpaEventNew(isDead ? VIR_SNIC_VDPA_TYPE_DISCONNECTED: VIR_SNIC_VDPA_TYPE_CONNECTED,
                             rpcClient->ip,
                             rpcClient->port);
    if (event) {
        // virObjectEventStateQueue(evState, event);
        VIR_INFO("Snic vdpa {ip:%s, port:%s} %s event",
                 rpcClient->ip, rpcClient->port,
                 isDead ? "disconnected": "connected");
    } else {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create snic vdpa event");
    }
}

/*
 * Return 0 if sync successfully, otherwise -1
 */
static int
SnicVdpaSyncState(void *apaque G_GNUC_UNUSED)
{
    /*
     * TODO 1. get all active snicdevobj from snicdevobjlist
     *      2. construct rpc api and send to vdpa service
     */
    return 0;
}


void
SnicVdpaInit(const char *ip, uint16_t port, uint32_t interval, uint32_t countToDeath, virObjectEventStatePtr eventState)
{
    int ret;

    if (rpcClient) {
        SnicVdpaDeinit();
    }
    rpcClient = virJSONRPCClientNew(ip, port);
    virJSONRPCClientEnableAutoSyncState(rpcClient, SnicVdpaSyncState, NULL);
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
