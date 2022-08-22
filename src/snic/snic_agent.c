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

virSNICUserNetworkAddressPtr
virSNICUserNetworkAddressCopy(virSNICUserNetworkAddressPtr dst,
                              virSNICUserNetworkAddressPtr src)
{
    if (dst && src) {
        *dst = *src;
    }
    return dst;
}


void
virSNICUserNetworkAddressFree(virSNICUserNetworkAddressPtr addr)
{
    VIR_FREE(addr);
}


void
virSNICUserNetworkAddressListFree(virSNICUserNetworkAddressListPtr list)
{
    size_t i;

    if (!list) {
        return;
    }

    for (i = 0; i < list->naddrs; i++) {
        virSNICUserNetworkAddressFree(list->addrs[i]);
    }

    VIR_FREE(list->addrs);
    VIR_FREE(list);
}


void
virSNICPhysicalFunctionFree(virSNICPhysicalFunctionPtr pf)
{
    size_t i;

    if (!pf) {
        return;
    }

    VIR_FREE(pf->type);
    for (i = 0; i < pf->num_supported_features; i++) {
        VIR_FREE(pf->supported_features[i]);
    }
    VIR_FREE(pf);
}


void
virSNICHardwareInfoFree(virSNICHardwareInfoPtr info)
{
    size_t i;

    if (!info) {
        return;
    }

    for (i = 0; i < info->npfs; i++) {
        virSNICPhysicalFunctionFree(info->pfs[i]);
    }
    VIR_FREE(info->pfs);
    VIR_FREE(info);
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


virSNICUserNetworkAddressPtr
SnicAgentAttachUserNetwork(virSNICUserNetworkConfigPtr config)
{
    const char *method = "AttachSmartNICUserNetworkVirt";
    g_autoptr(virJSONValue) feature = NULL;
    g_autoptr(virJSONValue) interface = NULL;
    virJSONValuePtr params = NULL;
    g_autoptr(virJSONRPCResponse) resp = NULL;
    g_autoptr(virSNICUserNetworkAddress) addr = NULL;
    const char *bdf = NULL;
    g_autofree char *bdf_str = NULL;
    size_t i = 0;

    feature = virJSONValueNewObject();
    for (i = 0; i < config->num_enabled_features; i++) {
        if (virJSONValueObjectAppendString(feature,
                                           config->enabled_features[i],
                                           "on") < 0) {
            virReportError(VIR_ERR_INTERNAL_ERROR,
                           "Failed to add enabled features to feature list");
            return NULL;
        }
    }
    for (i = 0; i < config->num_disabled_features; i++) {
        if (virJSONValueObjectAppendString(feature,
                                           config->disabled_features[i],
                                           "off") < 0) {
            virReportError(VIR_ERR_INTERNAL_ERROR,
                           "Failed to add disabled features to feature list");
            return NULL;
        }
    }

    bdf_str = virPCIDeviceAddressAsString(&(config->vf_addr.vf_bdf));
    if (virJSONValueObjectCreate(&interface,
                                 "s:port_uuid", config->port_uuid,
                                 "s:port_name", config->port_name,
                                 "s:mac", config->macaddr,
                                 "p:queue_num", config->queue_num,
                                 "p:queue_size", config->queue_size,
                                 "p:mtu", config->mtu,
                                 "p:vlan_id", config->vlan_id,
                                 "u:pf_id", config->vf_addr.pf_id,
                                 "u:vf_id", config->vf_addr.vf_id,
                                 "s:vf_bdf", bdf_str,
                                 "a:features", &feature,
                                 NULL) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create interface parameters");
        return NULL;
    }
    feature = NULL;

    if (virJSONValueObjectCreate(&params,
                                 "s:action", method,
                                 "a:interface", &interface,
                                 NULL) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create parameters for json-rpc method '%s'",
                       method);
        return NULL;
    }
    interface = NULL;

    if (SnicAgentRequest(method, params, &resp) < 0) {
        return NULL;
    }

    if (SnicAgentCheckError(method, resp) < 0) {
        return NULL;
    }

    addr = g_new0(virSNICUserNetworkAddress, 1);
    addr->pf_id = -1;
    addr->vf_id = -1;
    ignore_value(virJSONValueObjectGetNumberInt(resp->u.result,
                                                "pf_id", &addr->pf_id));
    ignore_value(virJSONValueObjectGetNumberInt(resp->u.result,
                                                "vf_id", &addr->vf_id));
    if (addr->pf_id == -1 || addr->vf_id == -1) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "pf_num and vf_num fields must be included");
        return NULL;
    }

    bdf = virJSONValueObjectGetString(resp->u.result, "vf_bdf");
    if (virPCIDeviceAddressParse((char *)bdf, &addr->vf_bdf) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to parse PCI config address '%s' "
                       "for snic user network", bdf);
        return NULL;
    }

    return  g_steal_pointer(&addr);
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

static virSNICPhysicalFunctionPtr
SnicAgentParsePhysicalFunction(virJSONValuePtr jpf)
{
    g_autoptr(virSNICPhysicalFunction) pf = NULL;
    const char *bdf;
    virJSONValuePtr features;
    size_t nfeatures;
    size_t i;

    pf = g_new0(virSNICPhysicalFunction, 1);

    bdf = virJSONValueObjectGetString(jpf, "bdf");
    if (virPCIDeviceAddressParse((char *)bdf, &pf->bdf) < 0) {
        return NULL;
    }

    pf->type = g_strdup(virJSONValueObjectGetString(jpf, "type"));
    pf->max_vfs = -1;
    pf->avail_vfs = -1;
    ignore_value(virJSONValueObjectGetNumberInt(jpf,
                                                "max_vfs", &pf->max_vfs));
    ignore_value(virJSONValueObjectGetNumberInt(jpf,
                                                "avail_vfs", &pf->avail_vfs));
    if (pf->type || pf->max_vfs == -1 || pf->avail_vfs == -1) {
        return NULL;
    }

    features = virJSONValueObjectGetArray(jpf, "supported_features");
    if (!features) {
        return NULL;
    }
    nfeatures = virJSONValueArraySize(features);
    pf->num_supported_features = nfeatures;
    for (i = 0; i < nfeatures; i++) {
        virJSONValuePtr entry = virJSONValueArrayGet(features, i);
        pf->supported_features[i] = g_strdup(virJSONValueGetString(entry));
    }

    return  g_steal_pointer(&pf);
}

static virSNICHardwareInfoPtr
SnicAgentParseHardwareInfo(virJSONValuePtr data)
{
    virJSONValuePtr jpfs = NULL;
    size_t npfs;
    size_t i;
    g_autoptr(virSNICHardwareInfo) info = NULL;

    if (!data) {
        return NULL;
    }

    if (!(jpfs = virJSONValueObjectGetArray(data, "physical_functions"))) {
        return NULL;
    }
    npfs = virJSONValueArraySize(jpfs);

    info = g_new0(virSNICHardwareInfo, 1);
    info->pfs =  g_new0(virSNICPhysicalFunctionPtr, npfs);
    info->npfs = npfs;
    for (i = 0; i < info->npfs; i++) {
        virJSONValuePtr entry = virJSONValueArrayGet(jpfs, i);
        info->pfs[i] = SnicAgentParsePhysicalFunction(entry);
        if (!info->pfs[i]) {
            return NULL;
        }
    }

    info->max_queues = -1;
    info->avail_queues = -1;
    ignore_value(virJSONValueObjectGetNumberInt(data,
                                                "max_queues",
                                                &info->max_queues));
    ignore_value(virJSONValueObjectGetNumberInt(data,
                                                "avail_queues",
                                                &info->avail_queues));
    if (info->max_queues == -1 || info->avail_queues == -1) {
        return NULL;
    }

    return  g_steal_pointer(&info);
}


virSNICHardwareInfoPtr
SnicAgentCollectHardwareVirt(void)
{
    const char *method = "DetachSmartNICUserNetworkVirt";
    virJSONValuePtr params = NULL;
    virJSONValuePtr data = NULL;
    g_autoptr(virJSONRPCResponse) resp = NULL;
    virSNICHardwareInfoPtr info = NULL;

    if (virJSONValueObjectCreate(&params,
                                 "s:action", method,
                                 NULL) < 0) {
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Failed to create parameters for json-rpc method '%s'",
                       method);
        return NULL;
    }

    if (SnicAgentRequest(method, params, &resp) < 0) {
        return NULL;
    }

    if (SnicAgentCheckError(method, resp) < 0) {
        return NULL;
    }

    data = virJSONValueObjectGetObject(resp->u.result, "data");
    info = SnicAgentParseHardwareInfo(data);
    if (!info) {
        g_autofree char *tmp = NULL;
        if (data) {
            tmp = virJSONValueToString(data, false);
        }
        virReportError(VIR_ERR_INTERNAL_ERROR,
                       "Invalid SNIC hardware reply '%s'",
                       data ? tmp : "");
        return NULL;
    }
    return info;
}

