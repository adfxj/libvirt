/*
 * snic_vdpa.h: snic-vdpa header file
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
#include "object_event.h"
#include "object_event_private.h"
#include "virsnicdevobjlist.h"
#include "jsonrpc_client.h"


void
SnicVdpaInit(const char *ip,
             uint16_t port,
             uint32_t interval,
             uint32_t countToDeath,
             virObjectEventStatePtr eventState,
             virSnicDevObjListPtr devs);

void
SnicVdpaDeinit(void);

bool SnicVdpaIsStateOK(void);

virJSONRPCClientPtr
SnicVdpaGetRpcClient(void);

int
SnicVdpaAddVF(const char *path, const char *bdf,
              const char *dom, const char *clnt_id);
int
SnicVdpaDelVF(const char *path, const char *bdf,
              const char *dom, const char *clnt_id);

virSNICDevQueryListPtr
SnicVdpaQuery(void);
