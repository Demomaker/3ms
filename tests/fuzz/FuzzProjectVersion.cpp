/*
 * FuzzProjectVersion.cpp - libFuzzer target for ProjectVersion parsing
 *
 * Copyright (c) 2026 LMMS Developers
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software Foundation,
 * Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include "ProjectVersion.h"

#include <QString>

#include <cstddef>
#include <cstdint>
#include <string>

// Project files carry an attacker-controlled creatorversion string that is
// parsed here and compared against UPGRADE_VERSIONS during import upgrades.
extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size == 0 || size > 4096)
	{
		return 0;
	}

	const QString version = QString::fromUtf8(
		reinterpret_cast<const char *>(data), static_cast<int>(size));
	const lmms::ProjectVersion parsed(version);
	(void)parsed.getMajor();
	(void)parsed.getMinor();
	(void)parsed.getPatch();
	(void)parsed.getLabels();

	// Exercise the const char * constructor (truncates at the first NUL)
	// and the comparison operators.
	const std::string bytes(reinterpret_cast<const char *>(data), size);
	const lmms::ProjectVersion viaCString(bytes.c_str());
	(void)(parsed <=> viaCString);
	(void)lmms::ProjectVersion::compare(parsed, viaCString);

	return 0;
}
