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


virSnicHeartbeatPtr virSnicHeartbeatNew(int interval,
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
    hb->dead = true;
    hb->client = opaque;
    hb->processCB = handleCB;
    hb->stateChangedCB = stateChangedCB;
    hb->freeCB = freeCB;

    return hb;
}


static void
virSnicHeartbeatProcess(virSnicHeartbeatPtr hb)
{
    int ret;

    ret = hb->processCB(hb->client, NULL);
    if (ret < 0) {
        hb->countToDeath--;
        if (!hb->dead && hb->countToDeath == 0) {
            /*
             * Case: the peer service stopped.
             */
            hb->dead = true;
            hb->stateChangedCB(hb->client, hb->dead);
            hb->countToDeath = hb->count;
        }
    } else if (ret == 1) {
        /*
         * Case: the peer service restarted.
         * To reflect the case that service id was changed,
         * we should firstly report the dead state, and immediately
         * the alive state
         */
        hb->countToDeath = hb->count;
        hb->stateChangedCB(hb->client, true);
        hb->stateChangedCB(hb->client, false);
        hb->dead = false;
    } else {
        hb->countToDeath = hb->count;
        /*
         * Case: the peer service is normal.
         */
        if (hb->dead) {
            hb->dead = false;
            hb->stateChangedCB(hb->client, hb->dead);
        }
    }

    return;
}


static void
virSnicHeartbeatThread(void *opaque)
{
    virSnicHeartbeatPtr hb = opaque;
    int i;

    while (!hb->quit) {
        i = 0;
        virSnicHeartbeatProcess(hb);
        while (i++ < hb->interval) {
            if (hb->quit) {
                break;
            }
            g_usleep(G_USEC_PER_SEC);
        }
    }

    virObjectUnref(hb);
}


int
virSnicHeartbeatStart(virSnicHeartbeatPtr hb)
{
    int ret = -1;
    virObjectLock(hb);
    if (hb->heartbeatThread.thread > 0) {
        VIR_DEBUG("Heartbeat timer already enabled");
        goto unlock_out;
    }
    virObjectRef(hb);
    if (virThreadCreateFull(&hb->heartbeatThread,
                            false,
                            virSnicHeartbeatThread,
                            "heartbeadthread",
                            false,
                            hb) < 0) {
        VIR_ERROR(_("Failed to create heartbeat thread"));
        virObjectUnref(hb);
        goto unlock_out;
    }
    ret = 0;
unlock_out:
    virObjectUnlock(hb);
    return ret;
}


int
virSnicHeartbeatStop(virSnicHeartbeatPtr hb)
{
    hb->quit = true;
    return 0;
}

bool
virSnicHeartbeatIsDead(virSnicHeartbeatPtr hb)
{
    return hb->dead;
}
