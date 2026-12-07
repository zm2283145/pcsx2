// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// SPDX-License-Identifier: GPL-3.0+

#pragma once

#include "common/Pcsx2Defs.h"

#include <memory>
#include <string>
#include <vector>

class Error;
class ThreadedFileReader;

/// Applies an xdelta3/VCDIFF patch to a disc image at load time, without modifying the image.
/// The patch is decoded once against the image, and only the blocks that differ from the
/// image (plus any blocks past its end) are kept in memory and served in place of the originals.
class XdeltaOverlay final
{
public:
	/// Returns the path of a patch sitting next to the image, or an empty string if there is none.
	/// Checked names, for "Game.iso": "Game.iso.xdelta", "Game.xdelta", "Game.iso.vcdiff", "Game.vcdiff".
	static std::string FindPatchForImage(const std::string& image_path);

	/// Decodes `patch_path` against the image read through `reader` (which must already be configured
	/// for `block_size`-byte blocks starting at the beginning of the file). Results are cached, so
	/// reopening the same image with the same patch does not decode it again.
	static std::shared_ptr<const XdeltaOverlay> Load(const std::string& image_path, const std::string& patch_path,
		ThreadedFileReader& reader, u32 block_size, u32 source_blocks, Error* error);

	const std::string& GetPatchPath() const { return m_patch_path; }
	u32 GetBlockSize() const { return m_block_size; }
	u32 GetBlockCount() const { return m_block_count; }
	size_t GetChangedBlockCount() const { return m_changed_blocks.size(); }

	/// Returns the patched contents of `lsn`, or nullptr if the block is identical to the source image.
	const u8* GetBlock(u32 lsn) const;

private:
	std::string m_patch_path;
	u32 m_block_size = 0;
	u32 m_block_count = 0;
	std::vector<u32> m_changed_blocks; // sorted
	std::vector<u8> m_data; // m_block_size bytes per entry of m_changed_blocks
};
