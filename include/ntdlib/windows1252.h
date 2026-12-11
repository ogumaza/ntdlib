// SPDX-License-Identifier: MIT

// Text in Windows-1252, the one-byte encoding of Western European text on Windows, decoded to UTF-8. GameCube and Wii
// discs from outside Japan have their titles in it, and some GBA sound drivers the names of their songs.

#pragma once

#include <cstdint>
#include <span>
#include <string>

namespace ntdlib
{

// Decodes Windows-1252 text to UTF-8. Bytes 0x00 to 0x7F are ASCII. Bytes 0xA0 to 0xFF are Latin-1 (U+00A0 to U+00FF).
// Microsoft's table of code page 1252 maps 0x80 to 0x9F: 0x92, for one, is U+2019, the right single quotation mark. The
// five codes that the table leaves undefined become %XX, with capital hex digits.
std::string DecodeWindows1252(std::span<const uint8_t> text);

} // namespace ntdlib
