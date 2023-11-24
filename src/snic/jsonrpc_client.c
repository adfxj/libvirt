/*
 * jsonrpc_client.c: json-rpc client implementation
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

#include "jsonrpc_client.h"
#include "virerror.h"
#include "virlog.h"
#include "viralloc.h"
#include "rpc/virnetsocket.h"
#include "virsocket.h"

#define VIR_FROM_THIS VIR_FROM_JSONRPC
VIR_LOG_INIT("snic.jsonrpc");

#define SYNC_RETRY_MAX_WAIT_COUNT   6

static virJSONRPCResponsePtr
virJSONRPCResponseNewError(int code,
                           const char *message,
                           virJSONValuePtr jdata)
{

    virJSONRPCResponsePtr resp;
    virJSONRPCErrorPtr error;

    resp = g_new0(virJSONRPCResponse, 1);
    resp->code = code;

    error = g_new0(virJSONRPCError, 1);
    error->code = code;
    error->message = g_strdup(message);
    error->data = virJSONValueCopy(jdata);

    resp->u.error = error;
    return resp;
}


static virJSONRPCResponsePtr
virJSONRPCResponseNew(virJSONValuePtr jresult)
{

    virJSONRPCResponsePtr resp;

    resp = g_new0(virJSONRPCResponse, 1);
    resp->code = 0;
    resp->u.result = virJSONValueCopy(jresult);
    return resp;
}


void
virJSONRPCResponseFree(virJSONRPCResponsePtr resp)
{

    if (!resp) {
        return;
    }

    if (resp->code) {
        VIR_FREE(resp->u.error->message);
        virJSONValueFree(resp->u.error->data);
        VIR_FREE(resp->u.error);
    } else {
        virJSONValueFree(resp->u.result);
    }

    VIR_FREE(resp);
}

static virClassPtr virJSONRPCClientClass;
static void virJSONRPCClientDispose(void *obj);

static int
virJSONRPCClientOnceInit(void)
{
    if (!VIR_CLASS_NEW(virJSONRPCClient, virClassForObjectLockable()))
        return -1;

    return 0;
}

VIR_ONCE_GLOBAL_INIT(virJSONRPCClient);

static void
virJSONRPCClientDispose(void *obj)
{
    virJSONRPCClientPtr client = obj;
    VIR_DEBUG("obj=%p", client);
}

virJSONRPCClientPtr
virJSONRPCClientNew(const char *name, const char *ip, uint16_t port)
{
    virJSONRPCClientPtr val;

    if (virJSONRPCClientInitialize() < 0)
        return NULL;

    if (!(val = virObjectLockableNew(virJSONRPCClientClass)))
        return NULL;

    val->name = g_strdup(name);
    val->ip = g_strdup(ip);
    val->port = g_strdup_printf("%u", port);
    val->heartbeat = NULL;
    val->state = VIR_JSONRPC_CLIENT_STATE_INIT;
    val->rpcId = 0;
    return val;
}


void
virJSONRPCClientFree(virJSONRPCClientPtr client)
{
    if (!client) {
        return;
    }

    VIR_FREE(client->name);
    VIR_FREE(client->ip);
    VIR_FREE(client->port);
    if (client->heartbeat) {
        virSnicHeartbeatStop(client->heartbeat);
        virObjectUnref(client->heartbeat);
    }
    virObjectUnref(client);
}

virJSONRPCClientState virJSONRPCClientGetState(virJSONRPCClientPtr client)
{
    return client->state;
}

static void virJSONRPCClientUpdateState(virJSONRPCClientPtr client,
                                        virJSONRPCClientState newState)
{
    VIR_DEBUG(_("rpcclient %s state transition: %d -> %d"),
                client->name, client->state, newState);
    client->state = newState;
    if (client->state == VIR_JSONRPC_CLIENT_STATE_OK) {
        client->stateChanged(client->heartbeatOpaque, false);
    } else if (client->state == VIR_JSONRPC_CLIENT_STATE_HEARTBEAT_DEAD) {
        client->stateChanged(client->heartbeatOpaque, true);
    }
}

static void
virJSONRPCClientSyncStateInternal(void *opaque)
{
    virJSONRPCClientPtr client = opaque;

    if (client->syncState && client->syncState(client->syncStateOpaque) < 0) {
        VIR_ERROR(_("Failed to sync snic state for %s"), client->name);
        virJSONRPCClientUpdateState(client, VIR_JSONRPC_CLIENT_STATE_SYNC_FAILED);
    } else {
        virJSONRPCClientUpdateState(client, VIR_JSONRPC_CLIENT_STATE_OK);
    }
}


static int
virJSONRPCClientSyncStateAsync(virJSONRPCClientPtr client)
{
    virThread syncThread;

    virObjectLock(client);
    if (client->state == VIR_JSONRPC_CLIENT_STATE_SYNCING ||
        (client->heartbeat && client->state < VIR_JSONRPC_CLIENT_STATE_HEARTBEAT_ALIVE)) {
        virObjectUnlock(client);
        return 0;
    }
    virJSONRPCClientUpdateState(client, VIR_JSONRPC_CLIENT_STATE_SYNCING);
    virObjectUnlock(client);
    if (virThreadCreateFull(&syncThread,
                            false,
                            virJSONRPCClientSyncStateInternal,
                            "syncstate",
                            false,
                            client) < 0) {
        VIR_ERROR(_("Failed to create syncstate thread for client %s"), client->name);
        return -1;
    }
    return 0;
}

/*
 * Enable AutoSyncState before heartbeat got enabled
 */
void virJSONRPCClientEnableAutoSyncState(virJSONRPCClientPtr client,
                                         virJSONRPCClientSyncStateCB syncState,
                                         void *opaque)
{
    client->syncStateOpaque = opaque;
    client->syncState = syncState;
}


static int
virJSONRPCClientHanldeHeartbeat(void *opaque,
                                virJSONValuePtr params G_GNUC_UNUSED)
{
    int ret;
    virJSONRPCClientPtr client = opaque;

    ret = client->handleHeartbeat(client->heartbeatOpaque);
    if (ret == 0 && client->state == VIR_JSONRPC_CLIENT_STATE_SYNC_FAILED) {
        if (!client->syncRetryWaitCount) {
            client->syncRetryWaitCount = SYNC_RETRY_MAX_WAIT_COUNT;
        }

        if (!(--client->syncRetryWaitCount) && client->syncState) {
            /* in the case that we detect the rpc client is OK, but failded to
             * synchronize with each other, we should also try to sync at intervals */
            virJSONRPCClientSyncStateAsync(client);
        }
    }
    return ret;
}


static void
virJSONRPCClientStateChangedCallback(void *opaque,
                                     bool isDead)
{
    virJSONRPCClientPtr client = opaque;

    if (!client->hasChangedAlive && isDead) {
        /* Don't call stateChanged callback for dead state if we never
         * enter alive state */
        return;
    }

    if (isDead) {
        virJSONRPCClientUpdateState(client, VIR_JSONRPC_CLIENT_STATE_HEARTBEAT_DEAD);
    } else {
        client->hasChangedAlive = true;
        virJSONRPCClientUpdateState(client, VIR_JSONRPC_CLIENT_STATE_HEARTBEAT_ALIVE);
        if (client->syncState) {
            virJSONRPCClientSyncStateAsync(client);
        } else {
            virJSONRPCClientUpdateState(client, VIR_JSONRPC_CLIENT_STATE_OK);
        }
    }
}


int virJSONRPCClientEnableHeartbeat(virJSONRPCClientPtr client,
                                    int interval,
                                    unsigned int countToDeath,
                                    virJSONRPCClientHandleHeartbeatCB handleHeartbeat,
                                    virJSONRPCClientStateChangedCB stateChangedCB,
                                    void *opaque)
{
    virSnicHeartbeatPtr hb = NULL;


    if (!(hb = virSnicHeartbeatNew(interval, countToDeath,
                                    client,
                                    virJSONRPCClientHanldeHeartbeat,
                                    virJSONRPCClientStateChangedCallback,
                                    virObjectFreeCallback))) {
        virReportError(VIR_ERR_INTERNAL_ERROR, "Register heartbeat failed for %s", client->name);
        return -1;
    }

    client->heartbeat = hb;
    client->handleHeartbeat = handleHeartbeat;
    client->stateChanged = stateChangedCB;
    client->heartbeatOpaque = opaque;

    /* heartbeat hold a reference to @client
     */
    virObjectRef(client);

    if (virSnicHeartbeatStart(client->heartbeat) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR, "%s heartbeat start failed", client->name);
        goto cleanup;
    }

    return 0;
cleanup:
    virObjectUnref(hb);
    client->heartbeat = hb;
    client->handleHeartbeat = NULL;
    client->stateChanged = NULL;
    client->heartbeatOpaque = NULL;

    return -1;
}


static char *
virJSONRPCClientRecv(virNetSocketPtr sock)
{
    int chunk_size = 4096;
    ssize_t size_recv = 0;
    ssize_t total_size_recv = 0;
    ssize_t buffer_size = 0;
    ssize_t buffer_left = 0;
    g_autofree char *reply = NULL;
    g_autoptr(virJSONValue) jreply = NULL;

    reply = g_malloc0(chunk_size);
    buffer_size = chunk_size;

    while (1) {
        buffer_left = buffer_size - total_size_recv  - 1;
        size_recv = virNetSocketRead(sock, reply + total_size_recv,
                                     buffer_left);
        VIR_DEBUG("receive %zu bytes", size_recv);
        if (size_recv < 0) {
            virReportError(VIR_ERR_INTERNAL_ERROR,
                           "Failed to receive rpc reply");
            return NULL;
        }
        if (size_recv == 0) {
            virReportError(VIR_ERR_INTERNAL_ERROR,
                           "Receive rpc reply timeout or peer closed");
            return NULL;
        }

        VIR_DEBUG("jrpc reply: %s", reply);
        jreply = virJSONValueFromString(reply);
        if (jreply) {
            break;
        }

        total_size_recv += size_recv ;
        VIR_DEBUG("buffer size %zu, receiving %zu bytes, continue to receiving......",
                  buffer_size, total_size_recv);
        if (total_size_recv + 1 == buffer_size) {
            reply = g_realloc(reply, buffer_size + chunk_size);
            memset(reply + buffer_size, 0, chunk_size);
            buffer_size += chunk_size;
        }
    }

    return g_steal_pointer(&reply);
}


static int
virJSONRPCClientSend(virNetSocketPtr sock,
                     const char *message)
{
    VIR_DEBUG("jrpc send: %s", message);
    if (virNetSocketWrite(sock, message, strlen(message)) <= 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to send rpc request: %s",
                       message);
        return -1;
    }

    return 0;
}

static int
virJSONRPCClientSendRequest(virJSONRPCClientPtr client,
                            const char *message,
                            int timeout,
                            char **result)
{
    virNetSocketPtr sock;
    int ret = -1;

    if (virNetSocketNewConnectTCP(client->ip, client->port,
                                  AF_INET, &sock) < 0) {
        return -1;
    }
    virNetSocketSetBlocking(sock, true);
    if (timeout > 0) {
        virNetSocketSetSendTimeout(sock, timeout);
        virNetSocketSetRecvTimeout(sock, timeout);
    }
    if (virJSONRPCClientSend(sock, message) < 0) {
        goto out;
    }

    *result = virJSONRPCClientRecv(sock);
    if (!*result) {
        goto out;
    }
    ret = 0;
out:
    virNetSocketClose(sock);
    virObjectUnref(sock);
    return ret;
}

static virJSONRPCResponsePtr
virJSONRPCClientParseResponse(const char *resp)
{
    g_autoptr(virJSONValue) jresp = NULL;
    virJSONValuePtr jresult = NULL;
    virJSONValuePtr jerror = NULL;

    jresp = virJSONValueFromString(resp);
    if (!jresp) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "jsonrpc response format invalid: %s",
                       resp);
        goto error;
    }

    jresult = virJSONValueObjectGetObject(jresp, "result");
    if (jresult) {
        return virJSONRPCResponseNew(jresult);
    }

    jerror = virJSONValueObjectGetObject(jresp, "error");
    if (jerror) {
        int code;
        const char *message;
        virJSONValuePtr jdata;

        if (virJSONValueObjectGetNumberInt(jerror, "code", &code)) {
            virReportError(VIR_ERR_INTERNAL_ERROR,
                           "jsonrpc response format invalid: "
                           "require code field: %s",
                            resp);
            goto error;
        }

        message = virJSONValueObjectGetString(jerror, "message");
        jdata = virJSONValueObjectGetObject(jerror, "data");
        return virJSONRPCResponseNewError(code, message, jdata);
    }

error:
    return virJSONRPCResponseNewError(-32700, "Parse error", NULL);
}


static void
virJSONRPCClientBuildRequest(virJSONRPCClientPtr client,
                             const char *method,
                             virJSONValuePtr jparam,
                             char **request)
{
    g_autoptr(virJSONValue) jrequest = NULL;

    g_atomic_int_add((int *)&client->rpcId, 1);

    ignore_value(virJSONValueObjectCreate(&jrequest,
                                          "s:jsonrpc", "2.0",
                                          "s:method", method,
                                          "A:params", &jparam,
                                          "u:id", client->rpcId,
                                          NULL));
    *request = virJSONValueToString(jrequest, false);
}


int
virJSONRPCClientCallMethod(virJSONRPCClientPtr client,
                           const char *method,
                           virJSONValuePtr jparam,
                           int timeout,
                           virJSONRPCResponsePtr *resp)
{
    int ret = -1;
    g_autofree char *reqstr = NULL;
    g_autofree char *respstr = NULL;

    /*
     * FIXME: check if client state is OK
     */

    virJSONRPCClientBuildRequest(client, method, jparam, &reqstr);
    ret = virJSONRPCClientSendRequest(client, reqstr, timeout, &respstr);
    if (ret) {
        return -1;
    }

    if (resp) {
        *resp = virJSONRPCClientParseResponse(respstr);
    }
    return 0;
}


int
virJSONRPCClientCallMethodParamStr(virJSONRPCClientPtr client,
                                   const char *method,
                                   const char *param,
                                   int timeout,
                                   virJSONRPCResponsePtr *resp)
{
    virJSONValuePtr jparam;

    jparam = virJSONValueFromString(param);
    if (!jparam) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Invalid json parameters provided");
        return -1;
    }

    return virJSONRPCClientCallMethod(client, method, jparam, timeout, resp);
}
