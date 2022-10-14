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

typedef int (*virSnicHeartbeatSendFunc)(void *client, virJSONValuePtr params);
typedef void (*virSnicHeartbeatDeadFunc)(void *client);
typedef void (*virSnicHeartbeatFreeFunc)(void *client);

typedef struct _virSnicHeartbeat virSnicHeartbeat;
typedef virSnicHeartbeat *virSnicHeartbeatPtr;
struct _virSnicHeartbeat{
    virObjectLockable parent;

    int interval;
    unsigned int count;
    unsigned int countToDeath;
    time_t intervalStart;
    int timer;

    virSnicHeartbeatSendFunc sendCB;
    virSnicHeartbeatDeadFunc deadCB;
    virSnicHeartbeatFreeFunc freeCB;
    void *client;
    const char *method;
};

virSnicHeartbeatPtr virSnicHeartbeatNew(int interval,
                                        unsigned int count,
                                        void *client,
                                        const char *method,
                                        virSnicHeartbeatSendFunc sendCB,
                                        virSnicHeartbeatDeadFunc deadCB,
                                        virSnicHeartbeatFreeFunc freeCB);

int virSnicHeartbeatStart(virSnicHeartbeatPtr hb);
int virSnicHeartbeatStop(virSnicHeartbeatPtr hb);