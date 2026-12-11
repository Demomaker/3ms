/*
 * FuzzDataFile.cpp - libFuzzer target for project file loading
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

#include "DataFile.h"

#include <QByteArray>
#include <QGuiApplication>

#include <cstddef>
#include <cstdint>

// A project file (.mmp/.mmpz) is the primary untrusted input of LMMS.
// Constructing a DataFile from raw bytes exercises XML parsing (including
// the compressed-file fallback) and the full version-upgrade chain.
//
// The upgrade chain currently contains GUI calls (e.g. a modal warning
// about problematic LADSPA plugins), so this target needs a QGuiApplication
// on the offscreen platform and findings must be triaged accordingly:
// timeouts caused by modal dialogs are real core/GUI coupling bugs, but
// they are not parser memory errors.
extern "C" int LLVMFuzzerInitialize(int *argc, char ***argv)
{
	(void)argc;
	(void)argv;
	static int staticArgc = 1;
	static char programName[] = "lmms-fuzz-datafile";
	static char *staticArgv[] = {programName, nullptr};
	static QGuiApplication application(staticArgc, staticArgv);
	return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	// Bound input size: project files are parsed as a whole DOM tree, and
	// unbounded inputs mostly fuzz the allocator rather than the parser.
	if (size == 0 || size > (1u << 20))
	{
		return 0;
	}

	try
	{
		const QByteArray bytes(
			reinterpret_cast<const char *>(data), static_cast<int>(size));
		lmms::DataFile file(bytes);
	}
	catch (...)
	{
		// Exceptions from Qt/containers are not fuzz findings; sanitizer
		// aborts and segfaults still terminate the process as usual.
	}

	return 0;
}
