// SPDX-License-Identifier: MIT

// LZO1X, a compression format of byte streams: literals and copies of earlier output, ended by a marker. The decoder
// comes from the Linux kernel's description of the stream, "LZO stream format as understood by Linux's LZO
// decompressor" (Documentation/staging/lzo.rst). src/common/lzo1x.cpp describes the stream.

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace ntdlib
{

// The `size` bytes that the raw LZO1X stream `data` holds. The stream has no header, and its end marker is the last
// thing in `data`. Throws FormatError if the stream is damaged or cut short, if it has bytes after its end marker, or
// if it holds more or fewer than `size` bytes.
std::vector<uint8_t> DecompressLzo1x(std::span<const uint8_t> data, std::size_t size);

} // namespace ntdlib
