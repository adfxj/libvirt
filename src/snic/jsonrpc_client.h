/*
 * jsonrpc_client.h: json-rpc client implementation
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

#pragma once

#include "virjson.h"
#include "virobject.h"
#include "snic_heartbeat.h"

/*
 * return 0 means everything is OK;
 *        1 means the connection is OK, but the service id changed,
 *          and the state should be sync with the other side
 *        -1 means the connection is lost or some bad error happens,
 *           and we consider this hearbeat is lost
 */
typedef int (*virJSONRPCClientHandleHeartbeatCB)(void *apaque);
typedef int (*virJSONRPCClientSyncStateCB)(void *apaque);
typedef void (*virJSONRPCClientStateChangedCB)(void *apaque, bool isDead);


typedef enum {
    VIR_JSONRPC_CLIENT_STATE_NONE,
    VIR_JSONRPC_CLIENT_STATE_INIT,
    VIR_JSONRPC_CLIENT_STATE_HEARTBEAT_DEAD,
    VIR_JSONRPC_CLIENT_STATE_HEARTBEAT_ALIVE,
    VIR_JSONRPC_CLIENT_STATE_SYNCING,
    VIR_JSONRPC_CLIENT_STATE_SYNC_FAILED,
    VIR_JSONRPC_CLIENT_STATE_OK,
} virJSONRPCClientState;


typedef struct _virJSONRPCClient virJSONRPCClient;
typedef virJSONRPCClient *virJSONRPCClientPtr;
struct _virJSONRPCClient{
    virObjectLockable parent;

    unsigned int rpcId;

    char *name;
    char *ip;
    char *port;
    virSnicHeartbeatPtr heartbeat;
    virJSONRPCClientState state;

    virJSONRPCClientHandleHeartbeatCB handleHeartbeat;
    void *heartbeatOpaque;     /* current is NULL, remember to free if not */

    virJSONRPCClientStateChangedCB stateChanged;

    virJSONRPCClientSyncStateCB syncState;
    void *syncStateOpaque;    /* current is rpcClient itself, remember to free if not */
    bool autoSync;
    int syncRetryWaitCount;
    bool hasChangedAlive;
};


typedef struct _virJSONRPCError virJSONRPCError;
typedef virJSONRPCError *virJSONRPCErrorPtr;
struct _virJSONRPCError{
    int code;
    char *message;
    virJSONValuePtr data;
};

typedef struct _virJSONRPCResponse virJSONRPCResponse;
typedef virJSONRPCResponse *virJSONRPCResponsePtr;
struct _virJSONRPCResponse{
    int code;
    union {
        virJSONValuePtr result;
        virJSONRPCErrorPtr error;
    } u;
};


void virJSONRPCResponseFree(virJSONRPCResponsePtr resp);
G_DEFINE_AUTOPTR_CLEANUP_FUNC(virJSONRPCResponse,
                              virJSONRPCResponseFree);

virJSONRPCClientPtr virJSONRPCClientNew(const char *name, const char *ip, uint16_t port);
void virJSONRPCClientFree(virJSONRPCClientPtr client);
virJSONRPCClientState virJSONRPCClientGetState(virJSONRPCClientPtr client);
void virJSONRPCClientEnableAutoSyncState(virJSONRPCClientPtr client,
                                         virJSONRPCClientSyncStateCB syncState,
                                         void *opaque);
int virJSONRPCClientEnableHeartbeat(virJSONRPCClientPtr client,
                                    int interval,
                                    unsigned int countToDeath,
                                    virJSONRPCClientHandleHeartbeatCB handleHeartbeat,
                                    virJSONRPCClientStateChangedCB stateChangedCB,
                                    void *opaque);

int virJSONRPCClientCallMethod(virJSONRPCClientPtr client,
                               const char *method,
                               virJSONValuePtr jparam,
                               int timeout,
                               virJSONRPCResponsePtr *resp);
int virJSONRPCClientCallMethodParamStr(virJSONRPCClientPtr client,
                                       const char *method,
                                       const char *param,
                                       int timeout,
                                       virJSONRPCResponsePtr *resp);
