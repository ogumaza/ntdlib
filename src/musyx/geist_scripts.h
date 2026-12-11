// SPDX-License-Identifier: MIT

// The calls of the song queue in Geist's level scripts (see ReadQueueCalls), and the paths of the scripts
// (LevelScripts). ntdlib/musyx/geist_levels.h gives the calls of the streams.

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "musyx/catalogue_parts.h"
#include "ntdlib/disc/game.h"

namespace ntdlib::musyx::detail
{

// A call of the song queue: the function that makes it, the offset of its word in the OLC file, the name by which the
// script loaded the song, and the volume that the queue gives it. The song or the volume is missing where the reader
// can't follow it.
struct QueueCall
{
    std::string function;
    uint32_t offset = 0;
    std::optional<std::string> song;
    std::optional<uint8_t> volume;
};

// The calls of the song queue in a level's OLC file, `olc`, in the order of the script's code. `name` names the file in
// the errors. Throws xsflib::FormatError if the file or its script module is damaged, or if the module isn't version 8.
//
// An OLC file starts with a little-endian header of 16 bytes: the version, 3, and the number of chunks. Each chunk
// follows, with a little-endian header of 16 bytes: its size and its type, then two words. The data follow, padded to
// 4 bytes. A chunk of type 0xF holds the level's script module (registered at 0x80084B70). The game keeps the module
// of the last such chunk: its loader (0x80085150) replaces the module at 0x804D4674. Each OLC file on Geist's disc has
// one. The module is big-endian.
// Its header of 0x24 bytes gives the version (a half, 8, as the loader at 0x80085150 requires), the number of
// functions (a half at +4) and the sizes of six sections from +8: the functions, the relocations, the names, the code,
// the data and the strings. The sections follow the header in that order. A function's entry has three words: the
// offset of its name in the names, the offset of its code, and its flags. A relocation has 12 bytes: the offset of a
// word of code, a value, then its type and its section in a byte each. A relocation of type 2 and section 2
// (0x800853BC) puts the address of the string at the value, in the strings, into the immediates of the word and the
// word after it.
//
// The script machine (0x80083360) decodes a word of code into an operation (bits 0 to 4), a sub-operation (bits 5 to
// 7), two registers (bits 8 to 11 and 12 to 15) and an immediate (bits 16 to 31). Register 0 holds 0, and register 1
// is the stack. A call passes its arguments on the stack, from offset 0. The callee takes a frame of N bytes. Its
// first argument, the script's object, is then at N. The object is the member block of the script's object in the
// game: VNSInit registers each script with an object and a block in the module's data (system call 0x8F0F,
// 0x80082EB0), and the game calls the script with that block (0x80084540). No two scripts on Geist's disc share a
// block.
//
// Each module holds the wrappers of the song queue by name: VNSLoadMidi(name) loads a song and returns its index
// (message 0x2410 to the sound system, 0x80171250). VNSPlayMidiV(song, volume) and VNSFadeMidiV(song, out, in, volume)
// queue it (0x801710E4 and 0x80170F64). VNSPlayMidi(song) and VNSFadeMidi(song, out, in) pass the volume 0x7F. The
// queue plays a volume of 0 at 127 (0x80170FEC and 0x8017115C).
//
// The reader follows each function's code in order, without its branches. It follows a register that holds a constant,
// a string, the script's object or a word of the object, through loads and stores of whole words. A script stores the
// song that VNSLoadMidi returns in a word of its object, and a later call passes that word. A call has its song where
// the same function stores one song in the word, and its volume where it passes a constant. Every call on Geist's disc
// passes a constant. Ten calls pass a word that their function stores no song in, and their song is missing.
std::vector<QueueCall> ReadQueueCalls(std::span<const uint8_t> olc, const std::string& name);

// The disc's paths of the level scripts, in the order of the levels: first the levels of the game's table at `levels`,
// in its order, then the other files "<name>/<name>.OLC" in the order of their paths in lower case. A level's entry
// has 20 bytes. Its first word is the address of the level's name, and an address of 0 ends the table.
std::vector<std::string> LevelScripts(const AnyCaseFiles& files, const disc::GameFiles& game, uint32_t levels);

} // namespace ntdlib::musyx::detail
