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
virSNICNetDefFree(virSNICNetDefPtr def)
{
    int i = 0;

    if (!def) {
        return;
    }

    VIR_FREE(def->port_name);

    for (i = 0; i < def->num_enabled_features; i++) {
        VIR_FREE(def->enabled_features[i]);
    }

    for (i = 0; i < def->num_disabled_features; i++) {
        VIR_FREE(def->disabled_features[i]);
    }
    VIR_FREE(def);
}


void
virSNICNetDefListFree(virSNICNetDefListPtr list)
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
