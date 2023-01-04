/*
 * qemu_snic.c: QEMU snic helper functions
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

#include "qemu_snic.h"
#include "virlog.h"
#include "viralloc.h"
#include "snic/snic.h"
#include "conf/domain_conf.h"

#define VIR_FROM_THIS VIR_FROM_QEMU

VIR_LOG_INIT("qemu.qemu_snic");


int
qemuSnicStartInterface(virDomainDefPtr def,
                       virDomainNetDefPtr net)
{
    return virSnicInterfaceAttach(def, net);
}

int
qemuSnicDestroyInterface(virDomainDefPtr def,
                         virDomainNetDefPtr net)
{
    return virSnicInterfaceDetach(def, net);
}

int
qemuSnicStartStorage(const virDomainDef *def,
                     virDomainDiskDefPtr disk)
{
    return virSnicStorageAttach((const virDomainDefPtr)def, disk);
}


int
qemuSnicDestroyStorage(virDomainDefPtr def,
                       virDomainDiskDefPtr disk)
{
    return virSnicStorageDetach((const virDomainDefPtr)def, disk);
}
