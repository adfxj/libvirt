/*
 * snic_conf.c: prase snic conf files
 *
 * Copyright (C) 2022 Chinatelecom, Inc.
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

#include <config.h>

#include "viralloc.h"
#include "virfile.h"
#include "virstring.h"
#include "virlog.h"
#include "configmake.h"
#include "virconf.h"
#include "virutil.h"
#include "snic_conf.h"


VIR_LOG_INIT("snic.snic_conf");

#define SNIC_CONF_FILE_BF2     SYSCONFDIR"/snic/snic-bf2.conf"
#define SNIC_CONF_FILE_BF2_DEV SYSCONFDIR"/snic/snic-bf2-device.conf"

static virSnicConf snic_conf;


/**
 * virSnicGetTotalQueues:
 *
 * Return total queue in snic conf
 */
uint32_t virSnicGetTotalQueues(void)
{
    return snic_conf.total_queues;
}

/* virSnicGetRPCServerInfo:
 *
 * Return snic rpc server info
 */
virSnicRPCServerInfoPtr virSnicGetRPCServerInfo(void)
{
    return &snic_conf.rpc_server;
}

/**
 * virSnicGetDeviceType:
 * @type: see virSnicDeviceTyper
 * Returns sinc device type info.
 */

virSnicDeviceTypePtr virSnicGetDeviceType(virSnicDeviceTyper type)
{
    virSnicDeviceTypePtr ret = NULL;

    switch (type) {
    case SNIC_DEVICE_TYPE_NET:
        ret = &snic_conf.net;
        break;

    case SNIC_DEVICE_TYPE_BLK:
         ret = &snic_conf.blk;
        break;

    case SNIC_DEVICE_TYPE_LAST:
    default:
        VIR_INFO("wrong device type(%d) for snic.", type);
        ret = NULL;
        break;
    };

    return ret;
}

static void virSnicDeviceTypeFree(virSnicDeviceTypePtr obj)
{
    size_t i;

    if (!obj) {
        return;
    }

    if (obj->pf_device_names) {
        for (i = 0; obj->pf_device_names[i]; i++) {
            VIR_FREE(obj->pf_device_names[i]);
        }
        VIR_FREE(obj->pf_device_names);
    }
}

/**
 * virSnicConfDispose:
 * destructor to release memory
 */
void virSnicConfDispose(void)
{
    if (!snic_conf.rpc_server.ip) {
        VIR_FREE(snic_conf.rpc_server.ip);
    }

    virSnicDeviceTypeFree(&snic_conf.net);
    virSnicDeviceTypeFree(&snic_conf.blk);

    memset(&snic_conf, 0, sizeof(snic_conf));
}


/**
 * virSnicConfigLoadBF2:
 * load sinc bf2  conf, if failed, virSnicConfDispose will be called in qemuStateCleanup
 *
 * Returns -1 in case of error, 0 in case of success.
 */
int virSnicConfigLoadBF2(void)
{
    g_autoptr(virConf) conf = NULL;
    g_autoptr(virConf) devconf = NULL;

    /* Just check the file is readable before opening it, otherwise
    * libvirt emits an error.
    */
    if (access(SNIC_CONF_FILE_BF2, R_OK) == -1) {
        VIR_INFO("Could not read snic bf2 config file %s", SNIC_CONF_FILE_BF2);
        return 0;
    }

    if (access(SNIC_CONF_FILE_BF2_DEV, R_OK) == -1) {
        VIR_INFO("Could not read snic bf2 device config file %s", SNIC_CONF_FILE_BF2_DEV);
        return 0;
    }
    if (!(conf = virConfReadFile(SNIC_CONF_FILE_BF2, 0)) ||
        !(devconf = virConfReadFile(SNIC_CONF_FILE_BF2_DEV, 0)))
        return -1;

    virSnicConfDispose();

    /* rpc server */
    if (virConfGetValueString(conf, "rpc_server_ip", &snic_conf.rpc_server.ip) < 0)
        return -1;

    if (virConfGetValueUInt(conf, "rpc_server_port", &snic_conf.rpc_server.port) < 0)
        return -1;

    snic_conf.rpc_server.interval = 5;
    if (virConfGetValueUInt(conf, "rpc_server_heartbeat_interval", &snic_conf.rpc_server.interval) < 0)
        return -1;

    snic_conf.rpc_server.countToDeath = 6;
    if (virConfGetValueUInt(conf, "rpc_server_heartbeat_count_to_death", &snic_conf.rpc_server.countToDeath) < 0)
        return -1;

    /* virt-net */
    if (virConfGetValueUInt(conf, "virt_net_vf_num_per_pf", &snic_conf.net.vf_num_per_pf) < 0)
        return -1;

    /* virt-blk */
    if (virConfGetValueUInt(conf, "virt_blk_vf_num_per_pf", &snic_conf.blk.vf_num_per_pf) < 0)
        return -1;

    /* others */
    if (virConfGetValueUInt(conf, "total_queues", &snic_conf.total_queues) < 0)
        return -1;

    /* virt-net bdfs */
    if (virConfGetValueStringList(devconf, "virt_net_pf_bdfs", false, &snic_conf.net.pf_device_names) < 0)
        return -1;

    snic_conf.net.pf_num = virStringListLength((const char *const *)snic_conf.net.pf_device_names);

    /* virt-blk bdfs */
    if (virConfGetValueStringList(devconf, "virt_blk_pf_bdfs", false, &snic_conf.blk.pf_device_names) < 0)
        return -1;

    snic_conf.blk.pf_num = virStringListLength((const char *const *)snic_conf.blk.pf_device_names);

    return 0;
}
