/*
 * snic_common.c: Common snic helper functions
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

#include "snic_common.h"
#include "virlog.h"
#include "viralloc.h"

#define VIR_FROM_THIS VIR_FROM_SNIC
VIR_LOG_INIT("snic.snic_common");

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
