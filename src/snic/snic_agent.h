/*
 * snic_agent.h: snic-agent header file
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

#include "snic_common.h"
#include "snic.h"
#include "object_event.h"
#include "object_event_private.h"
#include "virsnicdevobjlist.h"
#include "jsonrpc_client.h"

typedef struct SnicAgentSyncCtl {
    int flags;
    int rpc_ok;
} SnicAgentSyncCtl;

void
SnicAgentInit(const char *ip, 
              uint16_t port, 
              uint32_t interval, 
              uint32_t countToDeath, 
              virObjectEventStatePtr eventState);

void
SnicAgentDeinit(void);

bool SnicAgentIsStateOK(void);

virJSONRPCClientPtr
SnicAgentGetRpcClient(void);

void
SnicAgentSetSnicDevList(virSnicDevObjListPtr snic_devs);

int
SnicAgentSyncState(void *apaque);

int
SnicAgentSyncState2(virSnicDataPtr snicData);

int
SnicAgentAttachUserNetwork(virSNICNetDefPtr config);
int
SnicAgentDetachUserNetwork(const char *port_uuid);

int
SnicAgentAttachVolume(virSNICDiskDefPtr config);
int
SnicAgentDetachVolume(const char *bdfstr, const char *attachmentid);
int
SnicAgentResizeVolume(virSNICDiskDefPtr config, unsigned long long new_size);

virSNICDevQueryListPtr
SnicAgentQuery(void);


