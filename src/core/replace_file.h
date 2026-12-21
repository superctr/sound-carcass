/* A file written beside another put in its place.
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef SCEMU_REPLACE_FILE_H
#define SCEMU_REPLACE_FILE_H

#include <stdio.h>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace scemu::core
{

/* `from` renamed to `to` in one step, over the file that may be there, which stays as it was where this fails */
inline bool replace_file(const char *from, const char *to)
{
#ifdef _WIN32
	return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING) != 0;
#else
	return rename(from, to) == 0;
#endif
}

}

#endif
