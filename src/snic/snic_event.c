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

#include "snic_event.h"
#include "snic_common.h"
#include "virlog.h"

#define VIR_FROM_THIS VIR_FROM_SNIC
VIR_LOG_INIT("snic.snic_event");

static virClassPtr virSnicEventClass;
static virClassPtr virSnicAgentEventClass;
static virClassPtr virSnicVdpaEventClass;
static void virSnicEventDispose(void *obj);
static void virSnicAgentEventDispose(void *obj);
static void virSnicVdpaEventDispose(void *obj);

static virObjectEventStatePtr snicEventState;

static int
virSnicEventOnceInit(void)
{
    if (!VIR_CLASS_NEW(virSnicEvent, virClassForObjectEvent()))
        return -1;
    if (!VIR_CLASS_NEW(virSnicAgentEvent, virSnicEventClass))
        return -1;
    if (!VIR_CLASS_NEW(virSnicVdpaEvent, virSnicEventClass))
        return -1;

    return 0;
}

VIR_ONCE_GLOBAL_INIT(virSnicEvent);

static void
virSnicEventDispose(void *obj)
{
    virSnicEventPtr event = obj;
    VIR_DEBUG("obj=%p", event);
}

static void
virSnicAgentEventDispose(void *obj)
{
    virSnicAgentEventPtr event = obj;
    VIR_DEBUG("obj=%p", event);
}

static void
virSnicVdpaEventDispose(void *obj)
{
    virSnicVdpaEventPtr event = obj;
    VIR_DEBUG("obj=%p", event);
}

void
SnicEventDispatchDefaultFunc(virConnectPtr conn G_GNUC_UNUSED,
                             virObjectEventPtr event,
                             virConnectObjectEventGenericCallback cb,
                             void *cbopaque G_GNUC_UNUSED)
{
    switch ((virSnicEventID)(event->eventID)) {
    case VIR_EVENT_ID_SNIC_AGENT:
        {
            virSnicAgentEventPtr snicAgentEvent;

            snicAgentEvent = (virSnicAgentEventPtr)event;
            ((SnicAgentEventGenericCallback)cb)(snicAgentEvent->type,
                                                snicAgentEvent->ip,
                                                snicAgentEvent->port);
            break;
        }
    case VIR_EVENT_ID_SNIC_VDPA:
        {
            virSnicVdpaEventPtr snicVdpaEvent;

            snicVdpaEvent = (virSnicVdpaEventPtr)event;
            ((SnicVdpaEventGenericCallback)cb)(snicVdpaEvent->type,
                                               snicVdpaEvent->ip,
                                               snicVdpaEvent->port);
            break;
        }
    case VIR_EVENT_ID_SNIC_LAST:
        break;
    }

    VIR_WARN("Unexpected event ID %d", event->eventID);
    return;
}


void
SnicEventSetEventState(virObjectEventStatePtr eventState)
{
    snicEventState = eventState;
}


virObjectEventPtr
SnicAgentEventNew(int type, char *ip, char *port)
{
    virSnicAgentEventPtr ev = NULL;

    if (virSnicEventInitialize() < 0)
        return NULL;

    if (!(ev = virObjectEventNew(virSnicAgentEventClass,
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
    virSnicVdpaEventPtr ev = NULL;

    if (virSnicEventInitialize() < 0)
        return NULL;

    if (!(ev = virObjectEventNew(virSnicVdpaEventClass,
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
