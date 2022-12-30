/*
 * snic_heartbeat.h: snic heartbeat detection common functions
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
#pragma once

#include "virobject.h"
#include "virjson.h"

/*
 * return 0 means everything is OK;
 *        1 means the connection is OK, but the service id changed,
 *          and the state should be sync with the other side
 *        -1 means the connection is lost or some bad error happens,
 *           and we consider this hearbeat is lost
 */
typedef int (*virSnicHeartbeatProcessFunc)(void *client, virJSONValuePtr params);

typedef void (*virSnicHeartbeatDeadFunc)(void *client);
typedef void (*virSnicHeartbeatStateChanged)(void *apaque, bool isDead);
typedef void (*virSnicHeartbeatFreeFunc)(void *client);

typedef struct _virSnicHeartbeat virSnicHeartbeat;
typedef virSnicHeartbeat *virSnicHeartbeatPtr;
struct _virSnicHeartbeat{
    virObjectLockable parent;

    bool dead;
    int interval;
    unsigned int count;
    unsigned int countToDeath;
    time_t intervalStart;
    int timer;

    virSnicHeartbeatProcessFunc processCB;
    virSnicHeartbeatDeadFunc deadCB;
    virSnicHeartbeatFreeFunc freeCB;
    virSnicHeartbeatStateChanged  stateChangedCB;
    void *client;
    const char *method;
};

virSnicHeartbeatPtr virSnicHeartbeatNew(int interval,
                                        unsigned int count,
                                        void *client,
                                        const char *method,
                                        virSnicHeartbeatProcessFunc processCB,
                                        virSnicHeartbeatDeadFunc deadCB,
                                        virSnicHeartbeatFreeFunc freeCB);

virSnicHeartbeatPtr virSnicHeartbeatNew2(int interval,
                                         unsigned int count,
                                         void *opaque,
                                         virSnicHeartbeatProcessFunc processCB,
                                         virSnicHeartbeatStateChanged stateChangedCB,
                                         virSnicHeartbeatFreeFunc freeCB);

int virSnicHeartbeatStart(virSnicHeartbeatPtr hb);
int virSnicHeartbeatStart2(virSnicHeartbeatPtr hb);
int virSnicHeartbeatStop(virSnicHeartbeatPtr hb);
bool virSnicHeartbeatIsDead(virSnicHeartbeatPtr hb);
