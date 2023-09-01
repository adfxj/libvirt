/*
 * snic_event.c: Common snic event functions
 *
 * Copyright (C) 2022 Pengxiao Zhou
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
 */

#pragma once

#include "internal.h"
#include "conf/virconftypes.h"
#include "snic_conf.h"
#include "object_event.h"
#include "object_event_private.h"

typedef enum {
    VIR_EVENT_ID_SNIC_AGENT = 0,    /* SnicAgentEventGenericCallback */
    VIR_EVENT_ID_SNIC_VDPA,         /* SnicVdpaEventGenericCallback */

# ifdef VIR_ENUM_SENTINELS
    VIR_EVENT_ID_SNIC_LAST
# endif
} virSnicEventID;

typedef enum {
    VIR_SNIC_AGENT_EVENT_TYPE_CONNECTED = 0,
    VIR_SNIC_AGENT_EVENT_TYPE_DISCONNECTED,

    VIR_SNIC_AGENT_EVENT_TYPE_LAST
} virSnicAgentEventType;

typedef enum {
    VIR_SNIC_VDPA_EVENT_TYPE_CONNECTED = 0,
    VIR_SNIC_VDPA_EVENT_TYPE_DISCONNECTED,
    VIR_SNIC_VDPA_EVENT_TYPE_RESTARTED,

    VIR_SNIC_VDPA_EVENT_TYPE_LAST
} virSnicVdpaEventType;

struct _virSnicEvent {
    virObjectEvent parent;

    int type;
    char *ip;
    char *port;
};
typedef struct _virSnicEvent virSnicEvent;
typedef virSnicEvent *virSnicEventPtr;



typedef void (*SnicEventGenericCallback)(int eventID,
                                         int type,
                                         const char *ip,
                                         const char *port,
                                         void *opaque);

# define VIR_SNIC_EVENT_CALLBACK(cb) ((SnicEventGenericCallback)(cb))

void SnicEventDispatchDefaultFunc(virConnectPtr conn G_GNUC_UNUSED,
                                  virObjectEventPtr event,
                                  virConnectObjectEventGenericCallback cb,
                                  void *cbopaque);
void SnicEventSetEventState(virObjectEventStatePtr eventState);
int
SnicEventRegister(virSnicEventID eventID,
                  SnicEventGenericCallback callback,
                  void *opaque,
                  virFreeCallback freecb);
int
SnicEventDeregister(int callbackID);

virObjectEventPtr SnicAgentEventNew(int type, char *ip, char *port);
virObjectEventPtr SnicVdpaEventNew(int type, char *ip, char *port);
