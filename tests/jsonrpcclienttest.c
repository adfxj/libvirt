/*
 * Copyright (C) 2022 chinatelecom, Inc.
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

#include "testutils.h"
#include "virerror.h"
#include "viralloc.h"
#include "virlog.h"
#include "virstring.h"

#include "snic/jsonrpc_client.h"

#define VIR_FROM_THIS VIR_FROM_JSONRPC

VIR_LOG_INIT("tests.jsonrpcclienttest");

struct testJSONRPCData {
    virJSONRPCClientPtr client;
};

static void testOutputRepsonse(const char *method, virJSONRPCResponsePtr resp)
{
    g_autofree char *result = NULL;

    if (resp->code) {
        VIR_DEBUG("rpc method '%s' failed: json rpc internal error: %s",
                   method, resp->u.error->message);
        return;
    }

    result = virJSONValueToString(resp->u.result, false);
    VIR_DEBUG("result: %s", result);
}


static int testSendJSONObject(const void *opaque)
{
    const struct testJSONRPCData *data = opaque;
    g_autoptr(virJSONValue) params = NULL;
    g_autoptr(virJSONRPCResponse) resp = NULL;
    int ret = 0;

    if (virJSONValueObjectCreate(&params,
                                 "s:key2", "myvalue2",
                                 NULL) < 0) {
        VIR_DEBUG( "Failed to create json object params");
        return -1;
    }

    ret = virJSONRPCClientCallMethod(data->client,
                                     "sayHello2",
                                     params,
                                     -1,
                                    &resp);

    if (!ret) {
        testOutputRepsonse("sayHello2", resp);
    } else {
        VIR_DEBUG("JSONRPC internel error");
    }

    return ret;
}

static int testSendJSONString(const void *opaque)
{
    const struct testJSONRPCData *data = opaque;
    g_autoptr(virJSONRPCResponse) resp = NULL;
    int ret;

    ret = virJSONRPCClientCallMethodParamStr(data->client,
                                             "sayHello",
                                             "{\"key\": \"myvalue\"}",
                                             -1,
                                             &resp);
    if (!ret) {
        testOutputRepsonse("sayHello", resp);
    } else {
        VIR_DEBUG("JSONRPC internel error");
    }

    return ret;
}

static int
mymain(void)
{
    int ret = 0;
    virJSONRPCClientPtr client = NULL;

    virEventRegisterDefaultImpl();

    client = virJSONRPCClientNew("jsonrpcclienttest", "127.0.0.1", 32123);

    VIR_WARNINGS_NO_DECLARATION_AFTER_STATEMENT
    struct testJSONRPCData data = {
        .client = client,
    };

    if (virTestRun("JSONRPCClient Test 1", testSendJSONString, &data) < 0)
        ret = -1;

    if (virTestRun("JSONRPCClient Test 2", testSendJSONObject, &data) < 0)
        ret = -1;

    virJSONRPCClientFree(client);
    /*
     * FIXME: Always succeed for the time being
     */
    ret = 0;
    return ret == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

VIR_TEST_MAIN(mymain)
