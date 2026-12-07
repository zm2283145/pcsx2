// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#include "CDVD/XdeltaOverlay.h"
#include "CDVD/ThreadedFileReader.h"

#include "common/Console.h"
#include "common/Error.h"
#include "common/FileSystem.h"
#include "common/Path.h"
#include "common/Timer.h"

#include "pcsx2_xdelta3.h"

#include "fmt/format.h"

#include <algorithm>
#include <cstring>
#include <mutex>

namespace
{
	struct DecodeContext
	{
		ThreadedFileReader* reader;
		u32 block_size;
		u32 source_blocks;
		u64 source_size;

		std::vector<u8> read_buffer;

		// Window of the source used to compare decoded blocks against.
		std::vector<u8> compare_buffer;
		u32 compare_first_block = 0;
		u32 compare_block_count = 0;

		std::vector<u8> block;
		size_t block_fill = 0;
		u32 block_index = 0;

		std::vector<u32>* changed_blocks;
		std::vector<u8>* data;
	};

	static constexpr u32 COMPARE_WINDOW_BYTES = 1u << 20;

	static bool ReadSourceBlocks(DecodeContext& ctx, void* dst, u32 first_block, u32 count)
	{
		const int expected = static_cast<int>(count * ctx.block_size);
		return ctx.reader->ReadSync(dst, first_block, count) >= expected;
	}

	static int64_t ReadSourceCallback(void* opaque, uint64_t offset, void* dst, size_t size)
	{
		DecodeContext& ctx = *static_cast<DecodeContext*>(opaque);
		if (size == 0)
			return 0;
		if (offset >= ctx.source_size)
			return 0;

		size = static_cast<size_t>(std::min<u64>(size, ctx.source_size - offset));
		const u32 first = static_cast<u32>(offset / ctx.block_size);
		const u32 last = static_cast<u32>((offset + size + ctx.block_size - 1) / ctx.block_size);
		const u32 count = last - first;

		ctx.read_buffer.resize(static_cast<size_t>(count) * ctx.block_size);
		if (!ReadSourceBlocks(ctx, ctx.read_buffer.data(), first, count))
			return -1;

		std::memcpy(dst, ctx.read_buffer.data() + (offset - static_cast<u64>(first) * ctx.block_size), size);
		return static_cast<int64_t>(size);
	}

	static const u8* GetSourceBlockForCompare(DecodeContext& ctx, u32 index)
	{
		if (index < ctx.compare_first_block || index >= ctx.compare_first_block + ctx.compare_block_count)
		{
			const u32 window_blocks = std::max<u32>(1, COMPARE_WINDOW_BYTES / ctx.block_size);
			const u32 count = std::min(window_blocks, ctx.source_blocks - index);
			ctx.compare_buffer.resize(static_cast<size_t>(window_blocks) * ctx.block_size);
			if (!ReadSourceBlocks(ctx, ctx.compare_buffer.data(), index, count))
			{
				ctx.compare_block_count = 0;
				return nullptr;
			}
			ctx.compare_first_block = index;
			ctx.compare_block_count = count;
		}

		return ctx.compare_buffer.data() + static_cast<size_t>(index - ctx.compare_first_block) * ctx.block_size;
	}

	static bool FlushBlock(DecodeContext& ctx)
	{
		if (ctx.block_fill < ctx.block_size)
			std::memset(ctx.block.data() + ctx.block_fill, 0, ctx.block_size - ctx.block_fill);

		bool changed = true;
		if (ctx.block_index < ctx.source_blocks)
		{
			const u8* src = GetSourceBlockForCompare(ctx, ctx.block_index);
			if (!src)
				return false;
			changed = (std::memcmp(src, ctx.block.data(), ctx.block_size) != 0);
		}

		if (changed)
		{
			ctx.changed_blocks->push_back(ctx.block_index);
			ctx.data->insert(ctx.data->end(), ctx.block.begin(), ctx.block.end());
		}

		ctx.block_index++;
		ctx.block_fill = 0;
		return true;
	}

	static int WriteTargetCallback(void* opaque, const void* data, size_t size)
	{
		DecodeContext& ctx = *static_cast<DecodeContext*>(opaque);
		const u8* src = static_cast<const u8*>(data);
		while (size > 0)
		{
			if (ctx.block_index == UINT32_MAX)
				return 1;

			const size_t copy = std::min(size, static_cast<size_t>(ctx.block_size) - ctx.block_fill);
			std::memcpy(ctx.block.data() + ctx.block_fill, src, copy);
			ctx.block_fill += copy;
			src += copy;
			size -= copy;

			if (ctx.block_fill == ctx.block_size && !FlushBlock(ctx))
				return 1;
		}
		return 0;
	}

	struct CacheEntry
	{
		std::string key;
		std::shared_ptr<const XdeltaOverlay> overlay;
	};

	static std::mutex s_cache_mutex;
	static CacheEntry s_cache;
} // namespace

std::string XdeltaOverlay::FindPatchForImage(const std::string& image_path)
{
	const std::string_view stem = Path::StripExtension(image_path);
	const std::string candidates[] = {
		image_path + ".xdelta",
		std::string(stem) + ".xdelta",
		image_path + ".vcdiff",
		std::string(stem) + ".vcdiff",
	};

	for (const std::string& candidate : candidates)
	{
		if (candidate != image_path && FileSystem::FileExists(candidate.c_str()))
			return candidate;
	}

	return {};
}

const u8* XdeltaOverlay::GetBlock(u32 lsn) const
{
	const auto it = std::lower_bound(m_changed_blocks.begin(), m_changed_blocks.end(), lsn);
	if (it == m_changed_blocks.end() || *it != lsn)
		return nullptr;

	return m_data.data() + static_cast<size_t>(it - m_changed_blocks.begin()) * m_block_size;
}

std::shared_ptr<const XdeltaOverlay> XdeltaOverlay::Load(const std::string& image_path, const std::string& patch_path,
	ThreadedFileReader& reader, u32 block_size, u32 source_blocks, Error* error)
{
	FILESYSTEM_STAT_DATA patch_sd;
	FILESYSTEM_STAT_DATA image_sd;
	if (!FileSystem::StatFile(patch_path.c_str(), &patch_sd) || !FileSystem::StatFile(image_path.c_str(), &image_sd))
	{
		Error::SetStringFmt(error, "Unable to access patch '{}'.", Path::GetFileName(patch_path));
		return {};
	}

	const std::string key = fmt::format("{}|{}|{}|{}|{}|{}|{}|{}", image_path, image_sd.Size, image_sd.ModificationTime,
		patch_path, patch_sd.Size, patch_sd.ModificationTime, block_size, source_blocks);

	std::lock_guard<std::mutex> lock(s_cache_mutex);
	if (s_cache.overlay && s_cache.key == key)
		return s_cache.overlay;

	std::optional<std::vector<u8>> patch = FileSystem::ReadBinaryFile(patch_path.c_str());
	if (!patch.has_value() || patch->empty())
	{
		Error::SetStringFmt(error, "Unable to read patch '{}'.", Path::GetFileName(patch_path));
		return {};
	}

	auto overlay = std::make_shared<XdeltaOverlay>();
	overlay->m_patch_path = patch_path;
	overlay->m_block_size = block_size;

	DecodeContext ctx;
	ctx.reader = &reader;
	ctx.block_size = block_size;
	ctx.source_blocks = source_blocks;
	ctx.source_size = static_cast<u64>(source_blocks) * block_size;
	ctx.block.resize(block_size);
	ctx.changed_blocks = &overlay->m_changed_blocks;
	ctx.data = &overlay->m_data;

	Console.WriteLn("xdelta: Applying '%s' to '%s'...", Path::GetFileName(patch_path).data(),
		Path::GetFileName(image_path).data());
	Common::Timer timer;

	char decode_error[256];
	if (pcsx2_xd3_decode(patch->data(), patch->size(), ctx.source_size, ReadSourceCallback, WriteTargetCallback, &ctx,
			decode_error, sizeof(decode_error)) != 0)
	{
		Error::SetStringFmt(error, "Failed to apply patch '{}': {}", Path::GetFileName(patch_path), decode_error);
		return {};
	}

	if (ctx.block_fill > 0 && !FlushBlock(ctx))
	{
		Error::SetStringFmt(error, "Failed to apply patch '{}': source read error.", Path::GetFileName(patch_path));
		return {};
	}

	if (ctx.block_index == 0)
	{
		Error::SetStringFmt(error, "Patch '{}' produced an empty image.", Path::GetFileName(patch_path));
		return {};
	}

	overlay->m_block_count = ctx.block_index;
	overlay->m_data.shrink_to_fit();

	Console.WriteLn("xdelta: Patched image has %u blocks (source %u), %zu changed (%.1f MB), decoded in %.2f seconds.",
		overlay->m_block_count, source_blocks, overlay->m_changed_blocks.size(),
		static_cast<double>(overlay->m_data.size()) / 1048576.0, timer.GetTimeSeconds());

	s_cache.key = key;
	s_cache.overlay = overlay;
	return overlay;
}
