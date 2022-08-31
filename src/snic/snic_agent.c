/*
 * snic_agent.c: a proxy for snic-agent running on soc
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

#include "snic_agent.h"
#include "viralloc.h"
#include "virpci.h"
#include "virlog.h"
#include "virjson.h"
#include "jsonrpc_client.h"

#define VIR_FROM_THIS VIR_FROM_SNIC_AGENT
VIR_LOG_INIT("snic.snic_agent");

static virJSONRPCClientPtr rpcClient;


void
virSNICUserNetworkConfigFree(virSNICUserNetworkConfigPtr config)
{
    int i = 0;

    if (!config) {
        return;
    }

    VIR_FREE(config->port_name);

    for (i = 0; i < config->num_enabled_features; i++) {
        VIR_FREE(config->enabled_features[i]);
    }

    for (i = 0; i < config->num_disabled_features; i++) {
        VIR_FREE(config->disabled_features[i]);
    }
    VIR_FREE(config);
}


void
virSNICUserNetworkAddressListFree(virSNICUserNetworkAddressListPtr list)
{
    size_t i;

    if (!list) {
        return;
    }

    for (i = 0; i < list->naddrs; i++) {
        virPCIDeviceAddressFree(list->addrs[i]);
    }

    VIR_FREE(list->addrs);
    VIR_FREE(list);
}


void
SnicAgentInit(const char *ip, uint16_t port)
{
    virJSONRPCClientFree(rpcClient);
    rpcClient = virJSONRPCClientNew(ip, port);
}


void
SnicAgentDeinit(void)
{
    virJSONRPCClientFree(rpcClient);
}


static int
SnicAgentRequest(const char *method,
                 virJSONValuePtr params,
                 virJSONRPCResponsePtr *resp)
{
    if (!rpcClient) {
        virJSONValueFree(params);
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Snic agent unavailable, please initialize it at first");
        return -1;
    }
    return virJSONRPCClientCallMethod(rpcClient, method, params, resp);
}


static int
SnicAgentCheckError(const char *method, virJSONRPCResponsePtr resp)
{
    const char *status;

    if (resp->code) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "rpc method '%s' failed: json rpc internal error: %s",
                       method, resp->u.error->message);
        return -1;
    }

    status = virJSONValueObjectGetString(resp->u.result, "status");
    if (STRNEQ_NULLABLE(status, "OK")) {
        const char *message = virJSONValueObjectGetString(resp->u.result,
                                                          "message");
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "rpc method '%s' failed: %s",
                       method, message ? message: "Unknown error");
        return -1;
    }

    return 0;
}


int
SnicAgentAttachUserNetwork(virSNICUserNetworkConfigPtr config)
{
    const char *method = "AttachSmartNICUserNetworkVirt";
    g_autoptr(virJSONValue) feature = NULL;
    g_autoptr(virJSONValue) interface = NULL;
    virJSONValuePtr params = NULL;
    g_autoptr(virJSONRPCResponse) resp = NULL;
    g_autofree char *bdf_str = NULL;
    size_t i = 0;

    feature = virJSONValueNewObject();
    for (i = 0; i < config->num_enabled_features; i++) {
        if (virJSONValueObjectAppendString(feature,
                                           config->enabled_features[i],
                                           "on") < 0) {
            virReportError(VIR_ERR_INTERNAL_ERROR,
                           "Failed to add enabled features to feature list");
            return -1;
        }
    }
    for (i = 0; i < config->num_disabled_features; i++) {
        if (virJSONValueObjectAppendString(feature,
                                           config->disabled_features[i],
                                           "off") < 0) {
            virReportError(VIR_ERR_INTERNAL_ERROR,
                           "Failed to add disabled features to feature list");
            return -1;
        }
    }

    bdf_str = virPCIDeviceAddressAsString(&(config->vf_addr));
    if (virJSONValueObjectCreate(&interface,
                                 "s:port_uuid", config->port_uuid,
                                 "s:port_name", config->port_name,
                                 "s:mac", config->macaddr,
                                 "p:queue_num", config->queue_num,
                                 "p:queue_size", config->queue_size,
                                 "p:mtu", config->mtu,
                                 "p:vlan_id", config->vlan_id,
                                 "s:vf_bdf", bdf_str,
                                 "a:features", &feature,
                                 NULL) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create interface parameters");
        return -1;
    }
    feature = NULL;

    if (virJSONValueObjectCreate(&params,
                                 "s:action", method,
                                 "a:interface", &interface,
                                 NULL) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create parameters for json-rpc method '%s'",
                       method);
        return -1;
    }
    interface = NULL;

    if (SnicAgentRequest(method, params, &resp) < 0) {
        return -1;
    }

    if (SnicAgentCheckError(method, resp) < 0) {
        return -1;
    }

    return 0;
}

int
SnicAgentDetachUserNetwork(const char *port_uuid,
                           const char *port_name,
                           const char *mac)
{
    const char *method = "DetachSmartNICUserNetworkVirt";
    virJSONValuePtr params = NULL;
    g_autoptr(virJSONRPCResponse) resp = NULL;

    if (virJSONValueObjectCreate(&params,
                                 "s:action", method,
                                 "s:port_uuid", port_uuid,
                                 "s:port_name", port_name,
                                 "s:mac", mac,
                                 NULL) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create parameters for json-rpc method '%s'",
                       method);
        return -1;
    }

    if (SnicAgentRequest(method, params, &resp) < 0) {
        return -1;
    }

    if (SnicAgentCheckError(method, resp) < 0) {
        return -1;
    }

    return  0;
}
