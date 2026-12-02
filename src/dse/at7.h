// SPDX-License-Identifier: MIT

// AT7 packs, for the finder of DSE files (files.cpp): chunks of compressed or stored bytes that unpack to a table of
// files and the files. at7.cpp describes the chunks and the table.

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ntdlib::dse
{

// The bytes of the AT7 pack `pack`, unpacked. Nothing when `pack` isn't one, when a chunk is damaged, or when the
// bytes would come to more than `max_size`.
std::optional<std::vector<uint8_t>> UnpackAt7(std::span<const uint8_t> pack, std::size_t max_size);

// A file of an unpacked AT7 pack: its name in the pack's table and its bytes.
struct At7File
{
    std::string name;
    std::span<const uint8_t> bytes;
};

// The files that the table of the unpacked pack `unpacked` lists, in the table's order. Nothing when the table is
// damaged.
std::optional<std::vector<At7File>> At7Files(std::span<const uint8_t> unpacked);

} // namespace ntdlib::dse
