/*
 * qemu_snic.h: QEMU snic helper functions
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

#pragma once

#include "snic/snic.h"
#include "domain_conf.h"
#include "qemu_conf.h"

int
qemuSnicStartInterface(virDomainDefPtr def,
                       virDomainNetDefPtr net);


int
qemuSnicDestroyInterface(virDomainDefPtr def,
                         virDomainNetDefPtr net);


int
qemuSnicStartStorage(const virDomainDef *def,
                     virDomainDiskDefPtr disk);


int
qemuSnicDestroyStorage(virDomainDefPtr def,
                       virDomainDiskDefPtr disk);
