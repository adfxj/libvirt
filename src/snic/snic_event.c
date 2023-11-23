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

#include "viralloc.h"
#include "snic_event.h"
#include "snic_common.h"
#include "virlog.h"

#define VIR_FROM_THIS VIR_FROM_SNIC
VIR_LOG_INIT("snic.snic_event");

static virClassPtr virSnicEventClass;
static void virSnicEventDispose(void *obj);

static virObjectEventStatePtr snicEventState;

static int
virSnicEventOnceInit(void)
{
    if (!VIR_CLASS_NEW(virSnicEvent, virClassForObjectEvent()))
        return -1;

    return 0;
}

VIR_ONCE_GLOBAL_INIT(virSnicEvent);

static void
virSnicEventDispose(void *obj)
{
    virSnicEventPtr event = obj;
    VIR_DEBUG("obj=%p", event);

    VIR_FREE(event->ip);
    VIR_FREE(event->port);
}

void
SnicEventDispatchDefaultFunc(virConnectPtr conn G_GNUC_UNUSED,
                             virObjectEventPtr event,
                             virConnectObjectEventGenericCallback cb,
                             void *cbopaque)
{
    switch ((virSnicEventID)(event->eventID)) {
    case VIR_EVENT_ID_SNIC_AGENT:
    case VIR_EVENT_ID_SNIC_VDPA:
        {
            virSnicEventPtr snicEvent;

            snicEvent = (virSnicEventPtr)event;
            ((SnicEventGenericCallback)cb)(event->eventID, snicEvent->type,
                                           snicEvent->ip, snicEvent->port, cbopaque);
            break;
        }
    case VIR_EVENT_ID_SNIC_LAST:
        break;
    }

    return;
}


void
SnicEventSetEventState(virObjectEventStatePtr eventState)
{
    snicEventState = eventState;
}



int
SnicEventRegister(virSnicEventID eventID,
                  SnicEventGenericCallback callback,
                  void *opaque,
                  virFreeCallback freecb)
{
    int callbackID;

    if (virSnicEventInitialize() < 0)
        return -1;

    return virObjectEventStateRegisterID(NULL, snicEventState, NULL,
                                         NULL, NULL, virSnicEventClass,
                                         eventID,
                                         VIR_OBJECT_EVENT_CALLBACK(callback),
                                         opaque, freecb,
                                         true, &callbackID, false);
}


int
SnicEventDeregister(int callbackID)
{
    if (virObjectEventStateDeregisterID(NULL,
                                        snicEventState,
                                        callbackID, true) < 0)
        return -1;

    return 0;
}


virObjectEventPtr
SnicAgentEventNew(int type, char *ip, char *port)
{
    virSnicEventPtr ev = NULL;

    if (virSnicEventInitialize() < 0)
        return NULL;

    if (!(ev = virObjectEventNew(virSnicEventClass,
                                 SnicEventDispatchDefaultFunc,
                                 VIR_EVENT_ID_SNIC_AGENT,
                                 0, NULL, NULL, NULL))) {
        virReportError(VIR_ERR_INTERNAL_ERROR, "Failed to create snic agent event");
        return NULL;
    }
    ev->type = type;
    ev->ip = g_strdup(ip);
    ev->port = g_strdup(port);
    return (virObjectEventPtr)ev;
}


virObjectEventPtr
SnicVdpaEventNew(int type, char *ip, char *port)
{
    virSnicEventPtr ev = NULL;

    if (virSnicEventInitialize() < 0)
        return NULL;

    if (!(ev = virObjectEventNew(virSnicEventClass,
                                 SnicEventDispatchDefaultFunc,
                                 VIR_EVENT_ID_SNIC_VDPA,
                                 0, NULL, NULL, NULL))) {
        virReportError(VIR_ERR_INTERNAL_ERROR, "Failed to create snic vdpa event");
        return NULL;
    }

    ev->type = type;
    ev->ip = g_strdup(ip);
    ev->port = g_strdup(port);
    return (virObjectEventPtr)ev;
}
