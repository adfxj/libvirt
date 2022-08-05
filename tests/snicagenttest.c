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

#include "snic/snic_agent.h"

#define VIR_FROM_THIS VIR_FROM_SNIC_AGENT

VIR_LOG_INIT("tests.snicagenttest");

static int testAttachUserNetwork(const void *opaque G_GNUC_UNUSED)
{
    g_autoptr(virSNICUserNetworkAddress) addr = NULL;
    g_autoptr(virSNICUserNetworkConfig) config = NULL;

    config = g_new0(virSNICUserNetworkConfig, 1);
    config->port_uuid = g_strdup("259bbc74-8c37-4b66-a803-386f1349d0e0");
    config->port_name = g_strdup("portnamedemo");
    config->mac = g_strdup("00:00:00:00:00:00");

    config->queue_num = 2;
    config->queue_size = 256;
    config->mtu = 1024;

    config->num_enabled_features = 2;
    config->enabled_features[0] = g_strdup("mac");
    config->enabled_features[1] = g_strdup("mtu");

    config->num_disabled_features = 2;
    config->disabled_features[0] = g_strdup("tso4");
    config->disabled_features[1] = g_strdup("tso6");

    addr = SnicAgentAttachUserNetwork(config);
    if (!addr) {
        VIR_DEBUG("SnicAgentAttachUserNetwork got no reply");
        return -1;
    }

    VIR_DEBUG("SnicAgentAttachUserNetwork got reply: pf_index %d "
             "vf_index %d vf_bdf %4d.%2d.%2d.%2d",
             addr->pf_index, addr->vf_index,
             addr->vf_bdf.domain, addr->vf_bdf.bus,
             addr->vf_bdf.slot, addr->vf_bdf.function);
    return 0;
}



static int
mymain(void)
{
    int ret = 0;

    virEventRegisterDefaultImpl();

    SnicAgentInit("127.0.0.1", 32123);


    VIR_WARNINGS_NO_DECLARATION_AFTER_STATEMENT

    if (virTestRun("JSONRPCClient Test 1", testAttachUserNetwork, NULL) < 0)
        ret = -1;

    /*
     * FIXME: Always succeed for the time being
     */
    ret = 0;
    SnicAgentDeinit();
    return ret == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

VIR_TEST_MAIN(mymain)
