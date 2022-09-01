/*
 * snic_conf.c: prase snic-bf2.conf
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

#define SNIC_CONF_FILE SYSCONFDIR"/""snic-bf2.conf"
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

    case SNIC_DEVICE_TYPE_BLK_LAST:
    default:
        VIR_INFO("wrong type(%d) for snic, maybe %s is not prased.", type, SNIC_CONF_FILE);
        ret = NULL;
        break;
    };

    return ret;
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

    if (!snic_conf.net.pf_bdfs) {
        VIR_FREE(snic_conf.net.pf_bdfs);
    }

    if (!snic_conf.blk.pf_bdfs) {
        VIR_FREE(snic_conf.blk.pf_bdfs);
    }

    memset(&snic_conf, 0, sizeof(snic_conf));
}

/**
 * virQEMUDriverSincConfigLoadPFAddress:
 * @conf: content of snic conf file
 * @pf_bdfs_name: key string of pf
 * @snic_device_type: pointer of snic device type to be updated
 * get a snic device type info; allocated memory will be freed in virSnicConfDispose
 *
 * Returns -1 in case of error, 0 in case of success.
 */
static int
virQEMUDriverSincConfigLoadPFAddress(virConfPtr conf,
                                     const char* pf_bdfs_name,
                                     virSnicDeviceTypePtr snic_device_type)
{
    VIR_AUTOSTRINGLIST pf_addresses = NULL;
    size_t i;

    if (virConfGetValueStringList(conf, pf_bdfs_name, false, &pf_addresses) < 0)
        return -1;

    if (pf_addresses) {
        snic_device_type->pf_num = virStringListLength((const char *const *)pf_addresses);
        if (pf_addresses[0])
            snic_device_type->pf_bdfs = g_new0(virPCIDeviceAddress, snic_device_type->pf_num);

        for (i = 0; i < snic_device_type->pf_num; i++) {
            if (virPCIDeviceAddressParse(pf_addresses[i], &(snic_device_type->pf_bdfs[i])) < 0) {
                return -1;
            }

        }
    }
    return 0;
}

/**
 * virSnicConfigLoadFile:
 * load sinc conf, if failed, virSnicConfDispose will be called in qemuStateCleanup
 *
 * Returns -1 in case of error, 0 in case of success.
 */
int virSnicConfigLoadFile(void)
{
    g_autoptr(virConf) conf = NULL;

    /* Just check the file is readable before opening it, otherwise
    * libvirt emits an error.
    */
    if (access(SNIC_CONF_FILE, R_OK) == -1) {
        VIR_INFO("Could not read snic config file %s", SNIC_CONF_FILE);
        return 0;
    }

    if (!(conf = virConfReadFile(SNIC_CONF_FILE, 0)))
        return -1;

    virSnicConfDispose();

    /* rpc server */
    if (virConfGetValueString(conf, "rpc_server_ip", &snic_conf.rpc_server.ip) < 0)
        return -1;

    if (virConfGetValueUInt(conf, "rpc_server_port", &snic_conf.rpc_server.port) < 0)
        return -1;

    /* virt-net */
    if (virConfGetValueUInt(conf, "virt_net_pf_num", &snic_conf.net.pf_num) < 0)
        return -1;

    if (virQEMUDriverSincConfigLoadPFAddress(conf, "virt_net_pf_bdfs", &snic_conf.net) < 0)
        return -1;

    if (virConfGetValueUInt(conf, "virt_net_vf_num_per_pf", &snic_conf.net.vf_num_per_pf) < 0)
        return -1;

    /* virt-blk */
    if (virConfGetValueUInt(conf, "virt_blk_pf_num", &snic_conf.blk.pf_num) < 0)
        return -1;

    if (virQEMUDriverSincConfigLoadPFAddress(conf, "virt_blk_pf_bdfs", &snic_conf.blk) < 0)
        return -1;

    if (virConfGetValueUInt(conf, "virt_blk_vf_num_per_pf", &snic_conf.blk.vf_num_per_pf) < 0)
        return -1;

    /* others */
    if (virConfGetValueUInt(conf, "total_queues", &snic_conf.total_queues) < 0)
        return -1;

    return 0;
}
