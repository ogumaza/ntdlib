// SPDX-License-Identifier: MIT

// TGC files: one game of a GameCube disc that holds several, such as a demo disc or a collection. A TGC file is a
// header, then the game's disc header, bi2.bin, apploader, main.dol and file system table, then the game's files. The
// header gives the places of main.dol, the table and the files in the TGC file. The game's disc header and the table
// keep the offsets of the disc that the TGC was cut from. OpenTgc gives the game as a disc image with offsets that
// agree: the TGC file's bytes after its header, with the disc header's and the table's offsets rewritten.

#pragma once

#include <cstdint>
#include <memory>
#include <span>

#include "ntdlib/disc/image.h"
#include "ntdlib/disc/source.h"

namespace ntdlib::disc
{

// Whether a file whose first bytes are `header` is a TGC file. The magic word shows in 4 bytes.
bool IsTgc(std::span<const uint8_t> header);

// Opens the TGC file in `source` as a GameCube disc image. Its Format is "TGC". Throws Error if the header or the file
// system table places anything outside the file.
std::unique_ptr<Image> OpenTgc(std::unique_ptr<Source> source);

} // namespace ntdlib::disc
