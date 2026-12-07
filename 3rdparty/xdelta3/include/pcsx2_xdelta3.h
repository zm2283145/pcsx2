// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

// Minimal, C++-safe interface to the vendored xdelta3 (VCDIFF) decoder.
// xdelta3.h itself defines short macros (Q, W, Z) and pulls in windows.h,
// so it is only ever included from pcsx2_xdelta3.c.

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Reads up to `size` bytes of the source at `offset` into `dst`.
// Returns the number of bytes read (short only at end of source), or a negative value on error.
typedef int64_t (*pcsx2_xd3_read_source_fn)(void* ctx, uint64_t offset, void* dst, size_t size);

// Receives the next chunk of decoded target data, in order.
// Returns 0 to continue, or nonzero to abort decoding.
typedef int (*pcsx2_xd3_write_target_fn)(void* ctx, const void* data, size_t size);

// Decodes an in-memory VCDIFF/xdelta3 patch (DJW and FGK secondary compression are supported,
// LZMA is not) against a source of `source_size` bytes.
// Returns 0 on success. On failure, writes a message to `err` (if non-null) and returns nonzero.
int pcsx2_xd3_decode(const void* patch, size_t patch_size, uint64_t source_size,
	pcsx2_xd3_read_source_fn read_source, pcsx2_xd3_write_target_fn write_target, void* ctx,
	char* err, size_t err_size);

#ifdef __cplusplus
}
#endif
