// SPDX-License-Identifier: MIT

// The compressed data of the music files in games whose modified Krawall loads each module into RAM before it plays
// it. The comments of Unpack() in unpack.cpp give the stream's codes.

#pragma once

#include <cstdint>
#include <vector>

#include "xsflib/mapped_bytes.h"

namespace ntdlib::krawall
{

// Unpacks the data at `at`: a 3-byte size, then the compressed stream. Returns false if the stream is broken, runs
// past the end of `image` or makes more bytes than the size gives.
bool Unpack(xsflib::MappedBytes image, uint32_t at, std::vector<uint8_t>& out);

} // namespace ntdlib::krawall
