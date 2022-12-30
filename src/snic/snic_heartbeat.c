/*
 * snic_heartbeat.c: snic heartbeat detection common functions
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
 *
 */

#include "snic_heartbeat.h"
#include "virerror.h"
#include "virlog.h"
#include "viralloc.h"

#define VIR_FROM_THIS VIR_FROM_SNIC
VIR_LOG_INIT("snic.snic_heartbeat");

static virClassPtr virSnicHeartbeatClass;
static void virSnicHeartbeatDispose(void *obj);

static int 
virSnicHeartbeatOnceInit(void)
{
    if (!VIR_CLASS_NEW(virSnicHeartbeat, virClassForObjectLockable()))
        return -1;

    return 0;
}

VIR_ONCE_GLOBAL_INIT(virSnicHeartbeat);

static void
virSnicHeartbeatDispose(void *obj)
{
    virSnicHeartbeatPtr hb = obj;
    hb->freeCB(hb->client);
}

virSnicHeartbeatPtr
virSnicHeartbeatNew(int interval,
                    unsigned int count,
                    void *client,
                    const char *method,
                    virSnicHeartbeatProcessFunc hanldeCB,
                    virSnicHeartbeatDeadFunc deadCB,
                    virSnicHeartbeatFreeFunc freeCB)
{
    virSnicHeartbeatPtr hb = NULL;

    VIR_DEBUG("client=%p, interval=%d, count=%u", client, interval, count);

    if (virSnicHeartbeatInitialize() < 0)
        return NULL;

    if (!(hb = virObjectLockableNew(virSnicHeartbeatClass)))
        return NULL;

    hb->interval = interval;
    hb->count = count;
    hb->countToDeath = count;
    hb->timer = -1;
    hb->client = client;
    hb->method = method;
    hb->processCB = hanldeCB;
    hb->deadCB = deadCB;
    hb->freeCB = freeCB;

    return hb;
}


virSnicHeartbeatPtr virSnicHeartbeatNew2(int interval,
                                         unsigned int count,
                                         void *opaque,
                                         virSnicHeartbeatProcessFunc handleCB,
                                         virSnicHeartbeatStateChanged stateChangedCB,
                                         virSnicHeartbeatFreeFunc freeCB)
{
    virSnicHeartbeatPtr hb = NULL;

    VIR_DEBUG("client=%p, interval=%d, count=%u", opaque, interval, count);

    if (virSnicHeartbeatInitialize() < 0)
        return NULL;

    if (!(hb = virObjectLockableNew(virSnicHeartbeatClass)))
        return NULL;

    hb->interval = interval;
    hb->count = count;
    hb->countToDeath = count;
    hb->timer = -1;
    hb->dead = true;
    hb->client = opaque;
    hb->processCB = handleCB;
    hb->stateChangedCB = stateChangedCB;
    hb->freeCB = freeCB;

    return hb;
}


static bool
virSnicHeartbeatTimerInternal(virSnicHeartbeatPtr hb, virJSONValuePtr *params)
{
    time_t now = time(NULL);
    int timeval;

    if ((hb->interval <= 0) || (hb->intervalStart == 0))
        return false;

    if ((now - hb->intervalStart) < hb->interval) {
        timeval = hb->interval - (now - hb->intervalStart);
        virEventUpdateTimeout(hb->timer, timeval * 1000);
        return false;
    }

    if (hb->countToDeath == 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR, "No response from client %p for %d heartbeat requests",
                       hb->client, hb->count);
        return true;
    } else {
        if (virJSONValueObjectCreate(params,
                                     "s:action", hb->method,
                                     NULL) < 0) {
            virReportError(VIR_ERR_INTERNAL_ERROR,
                           "Failed to create parameters for method '%s'",
                           hb->method);
            return false;
        }
        hb->countToDeath--;
        hb->intervalStart = now;
        virEventUpdateTimeout(hb->timer, hb->interval * 1000);
    }

    return false;
}


static void
virSnicHeartbeatTimer(int timer G_GNUC_UNUSED, void *opaque)
{
    virSnicHeartbeatPtr hb = (virSnicHeartbeatPtr)opaque;
    g_autoptr(virJSONValue) params = NULL;
    void *client = NULL;
    bool dead;

    virObjectRef(hb);

    virObjectLock(hb);
    client = hb->client;
    dead = virSnicHeartbeatTimerInternal(hb, &params);
    virObjectUnlock(hb);

    if (!dead && !params) {
        virObjectUnref(hb);
        return;
    }

    if (dead) {
        hb->deadCB(client);
    } else if (hb->processCB(client, params) < 0) {
        VIR_WARN("Failed to send heartbeat request for %p", client);
    }

    virObjectUnref(hb);
    return;
}


static void
virSnicHeartbeatTimer2(int timer G_GNUC_UNUSED, void *opaque)
{
    virSnicHeartbeatPtr hb = (virSnicHeartbeatPtr)opaque;
    g_autoptr(virJSONValue) params = NULL;
    int timeval;
    int ret;
    time_t now = time(NULL);

    virObjectRef(hb);
    if (hb->interval < 0) {
        goto cleanup;
    }

    if ((now - hb->intervalStart) < hb->interval) {
        timeval = hb->interval - (now - hb->intervalStart);
        virEventUpdateTimeout(hb->timer, timeval * 1000);
        goto cleanup;
    }

    ret = hb->processCB(hb->client, NULL);
    if (ret < 0) {
        hb->countToDeath--;
        if (!hb->dead && hb->countToDeath == 0) {
            hb->dead = true;
            hb->stateChangedCB(hb->client, hb->dead);
            hb->countToDeath = hb->count;
        }
    } else if (ret == 1) {
        /*
         * to reflect the case that service id was changed,
         * we should firstly report the dead state, and immediately
         * the alive state
         */
        hb->countToDeath = hb->count;
        hb->stateChangedCB(hb->client, true);
        hb->stateChangedCB(hb->client, false);
        hb->dead = false;
    } else {
        hb->countToDeath = hb->count;
        if (hb->dead) {
            hb->dead = false;
            hb->stateChangedCB(hb->client, hb->dead);
        }
    }
    hb->intervalStart = time(NULL);
    virEventUpdateTimeout(hb->timer, hb->interval * 1000);
cleanup:
    virObjectUnref(hb);
    return;
}

int
virSnicHeartbeatStart(virSnicHeartbeatPtr hb)
{
    virObjectLock(hb);
    if (hb->timer >= 0) {
        VIR_DEBUG("Heartbeat timer already enabled");
        virObjectUnlock(hb);
        return -1;
    }

    hb->intervalStart = time(NULL);
    hb->timer = virEventAddTimeout(hb->interval * 1000, virSnicHeartbeatTimer,
                                   hb, virObjectFreeCallback);
    if (hb->timer < 0) {
        VIR_DEBUG("Add heartbeat timer failed");
        virObjectUnlock(hb);
        return -1;
    }
    VIR_INFO("Snic agent heartbeat started");

    virObjectRef(hb);
    virObjectUnlock(hb);
    return 0;
}


int
virSnicHeartbeatStart2(virSnicHeartbeatPtr hb)
{
    virObjectLock(hb);
    if (hb->timer >= 0) {
        VIR_DEBUG("Heartbeat timer already enabled");
        virObjectUnlock(hb);
        return -1;
    }

    /* Send heartbeat immidiately */
    hb->timer = virEventAddTimeout(0, virSnicHeartbeatTimer2,
                                   hb, virObjectFreeCallback);
    if (hb->timer < 0) {
        VIR_DEBUG("Add heartbeat timer failed");
        virObjectUnlock(hb);
        return -1;
    }
    VIR_INFO("Snic agent heartbeat started");

    virObjectRef(hb);
    virObjectUnlock(hb);
    return 0;
}


int
virSnicHeartbeatStop(virSnicHeartbeatPtr hb)
{
    virObjectLock(hb);
    if (hb->timer < 0) {
        VIR_DEBUG("Heartbeat timer already disabled");
        virObjectUnlock(hb);
        return -1;
    }

    virEventRemoveTimeout(hb->timer);
    hb->timer = -1;

    VIR_INFO("Snic agent heartbeat stopped");

    virObjectUnref(hb);
    virObjectUnlock(hb);
    return 0;
}

bool
virSnicHeartbeatIsDead(virSnicHeartbeatPtr hb)
{
    return hb->dead;
}
