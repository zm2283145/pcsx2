// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

// Decoder-only build of xdelta3 3.1.0, plus a small callback-driven wrapper.

#define XD3_ENCODER 0
#define XD3_MAIN 0
#define NOT_MAIN 0
#define REGRESSION_TEST 0
#define XD3_DEBUG 0
#define PYTHON_MODULE 0
#define SWIG_MODULE 0
#define SECONDARY_DJW 1
// xdelta3-fgk.h references encoder-only helpers unconditionally, so FGK can't be built decoder-only.
#define SECONDARY_FGK 0
#define SECONDARY_LZMA 0
#define XD3_USE_LARGEFILE64 1
#define XD3_USE_LARGESIZET 1

#if defined(_WIN64) || defined(__LP64__) || defined(_LP64) || defined(__x86_64__) || defined(__aarch64__)
#define SIZEOF_SIZE_T 8
#else
#define SIZEOF_SIZE_T 4
#endif
#if defined(_WIN32) || !(defined(__LP64__) || defined(_LP64))
#define SIZEOF_UNSIGNED_LONG 4
#else
#define SIZEOF_UNSIGNED_LONG 8
#endif
#define SIZEOF_UNSIGNED_LONG_LONG 8
#define SIZEOF_UNSIGNED_INT 4

#include "xdelta3.c"

#include "pcsx2_xdelta3.h"

#include <stdarg.h>

#define PCSX2_XD3_BLOCK_SHIFT 20
#define PCSX2_XD3_BLOCK_SIZE ((usize_t)1 << PCSX2_XD3_BLOCK_SHIFT)
#define PCSX2_XD3_CACHE_BLOCKS 32

typedef struct pcsx2_xd3_cache_entry
{
	xoff_t blkno;
	usize_t size;
	uint64_t last_use;
	uint8_t* data;
} pcsx2_xd3_cache_entry;

static void pcsx2_xd3_set_error(char* err, size_t err_size, const char* fmt, ...)
{
	va_list ap;
	if (!err || err_size == 0)
		return;
	va_start(ap, fmt);
	vsnprintf(err, err_size, fmt, ap);
	va_end(ap);
}

static int pcsx2_xd3_get_block(xd3_source* source, pcsx2_xd3_cache_entry* cache, uint64_t* use_counter,
	uint64_t source_size, pcsx2_xd3_read_source_fn read_source, void* ctx, char* err, size_t err_size)
{
	const xoff_t blkno = source->getblkno;
	const uint64_t offset = (uint64_t)blkno << PCSX2_XD3_BLOCK_SHIFT;
	pcsx2_xd3_cache_entry* victim = &cache[0];
	usize_t want;
	int64_t got;
	int i;

	for (i = 0; i < PCSX2_XD3_CACHE_BLOCKS; i++)
	{
		if (cache[i].blkno == blkno)
		{
			cache[i].last_use = ++(*use_counter);
			source->curblkno = blkno;
			source->onblk = cache[i].size;
			source->curblk = cache[i].data;
			return 0;
		}
		if (cache[i].last_use < victim->last_use)
			victim = &cache[i];
	}

	if (offset >= source_size)
	{
		pcsx2_xd3_set_error(err, err_size, "Patch reads past the end of the source (block %llu).", (unsigned long long)blkno);
		return -1;
	}

	want = (usize_t)((source_size - offset) < PCSX2_XD3_BLOCK_SIZE ? (source_size - offset) : PCSX2_XD3_BLOCK_SIZE);
	got = read_source(ctx, offset, victim->data, (size_t)want);
	if (got != (int64_t)want)
	{
		victim->blkno = XOFF_T_MAX;
		victim->last_use = 0;
		pcsx2_xd3_set_error(err, err_size, "Failed to read source at offset %llu.", (unsigned long long)offset);
		return -1;
	}

	victim->blkno = blkno;
	victim->size = want;
	victim->last_use = ++(*use_counter);
	source->curblkno = blkno;
	source->onblk = want;
	source->curblk = victim->data;
	return 0;
}

int pcsx2_xd3_decode(const void* patch, size_t patch_size, uint64_t source_size,
	pcsx2_xd3_read_source_fn read_source, pcsx2_xd3_write_target_fn write_target, void* ctx,
	char* err, size_t err_size)
{
	xd3_stream stream;
	xd3_config config;
	xd3_source source;
	pcsx2_xd3_cache_entry cache[PCSX2_XD3_CACHE_BLOCKS];
	uint8_t* cache_mem;
	uint64_t use_counter = 0;
	int result = -1;
	int ret;
	int i;

	if (err && err_size > 0)
		err[0] = '\0';

	if (!patch || patch_size == 0)
	{
		pcsx2_xd3_set_error(err, err_size, "Patch file is empty.");
		return -1;
	}

	cache_mem = (uint8_t*)malloc((size_t)PCSX2_XD3_BLOCK_SIZE * PCSX2_XD3_CACHE_BLOCKS);
	if (!cache_mem)
	{
		pcsx2_xd3_set_error(err, err_size, "Out of memory.");
		return -1;
	}
	for (i = 0; i < PCSX2_XD3_CACHE_BLOCKS; i++)
	{
		cache[i].blkno = XOFF_T_MAX;
		cache[i].size = 0;
		cache[i].last_use = 0;
		cache[i].data = cache_mem + (size_t)i * PCSX2_XD3_BLOCK_SIZE;
	}

	memset(&stream, 0, sizeof(stream));
	memset(&source, 0, sizeof(source));
	xd3_init_config(&config, 0);

	if ((ret = xd3_config_stream(&stream, &config)) != 0)
	{
		pcsx2_xd3_set_error(err, err_size, "xdelta3 init failed: %s", xd3_strerror(ret));
		free(cache_mem);
		return -1;
	}

	source.blksize = PCSX2_XD3_BLOCK_SIZE;
	source.name = "source";
	source.max_winsize = (xoff_t)PCSX2_XD3_BLOCK_SIZE * PCSX2_XD3_CACHE_BLOCKS;
	source.curblkno = XOFF_T_MAX;

	xd3_avail_input(&stream, (const uint8_t*)patch, (usize_t)patch_size);
	stream.flags |= XD3_FLUSH;

	for (;;)
	{
		ret = xd3_decode_input(&stream);
		switch (ret)
		{
			case XD3_INPUT:
				// The whole patch has been consumed.
				if ((ret = xd3_close_stream(&stream)) != 0)
				{
					pcsx2_xd3_set_error(err, err_size, "Patch is truncated: %s", xd3_errstring(&stream));
					goto done;
				}
				result = 0;
				goto done;

			case XD3_GOTHEADER:
				if ((ret = xd3_set_source_and_size(&stream, &source, (xoff_t)source_size)) != 0)
				{
					pcsx2_xd3_set_error(err, err_size, "xdelta3 source setup failed: %s", xd3_strerror(ret));
					goto done;
				}
				continue;

			case XD3_WINSTART:
			case XD3_WINFINISH:
				continue;

			case XD3_OUTPUT:
				if (stream.avail_out > 0 && write_target(ctx, stream.next_out, (size_t)stream.avail_out) != 0)
				{
					if (err && err_size > 0 && err[0] == '\0')
						pcsx2_xd3_set_error(err, err_size, "Decoding was aborted.");
					goto done;
				}
				xd3_consume_output(&stream);
				continue;

			case XD3_GETSRCBLK:
				if (pcsx2_xd3_get_block(&source, cache, &use_counter, source_size, read_source, ctx, err, err_size) != 0)
					goto done;
				continue;

			default:
			{
				const char* msg = xd3_errstring(&stream);
				pcsx2_xd3_set_error(err, err_size, "xdelta3 decode error: %s%s%s",
					xd3_strerror(ret) ? xd3_strerror(ret) : "unknown error",
					(msg && msg[0]) ? " - " : "", msg ? msg : "");
				goto done;
			}
		}
	}

done:
	xd3_free_stream(&stream);
	free(cache_mem);
	return result;
}
