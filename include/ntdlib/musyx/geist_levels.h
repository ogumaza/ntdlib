// SPDX-License-Identifier: MIT

// The streams of Geist's levels (USA). A level's OLC file (`<level>/<level>.OLC`) contains the SLT table of the level's
// pack of streams (nspace/sdf_pack.h) and the level's script, whose calls play the streams. src/musyx/geist_scripts.h
// gives the layout of an OLC file and of its script module.
//
// An SLT table is the data of an OLC chunk of type 0x18 or 0x19, little-endian. The game's loader of both chunks
// (0x8016BCC0 in main.dol, registered by 0x8016ACA4) swaps the bytes in place and keeps the table in one of two slots
// at 0x8046E3E8: a chunk of type 0x18 in the first, one of type 0x19 in the second. The table starts with the version
// (4) and the number of entries, then 0x80 bytes that start with the pack's name ("01a_x.sdf_GC"), then the entries.
// The loader takes the table only when its size is exactly that of its entries. An entry has 0x34 bytes: its ID, the
// pack's sector at which it starts, the number of its descriptors (a signed byte at +8, at most three), three
// descriptors of 0xC bytes from +0xC, and the sum of the descriptors' sector counts at +0x30. A descriptor gives its
// type ('R', 'A' or 'M') in its first byte, then a byte and halves at +2, +4, +6 and +0xA (see SltDescriptor).
//
// The game opens an entry's pack at "/<name>/<name><extension>": the pack's name without its extension, a slash, and
// the name (0x8016B710, through 0x80015A44). The disc's library matches paths in any case. The pack of a chunk of type
// 0x18 is on the disc for every level that has one. Every level's chunk of type 0x19 names "commonl.sdf". That file
// isn't on the disc.

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "ntdlib/disc/game.h"

namespace ntdlib::musyx
{

// The types of the chunks of an OLC file that contain SLT tables: the level's pack, and the common pack.
inline constexpr uint32_t kSltLevelChunk = 0x18;
inline constexpr uint32_t kSltCommonChunk = 0x19;

// A descriptor of an SLT entry: one sub-stream of the entry. The game opens a reader for each (0x8003C48C). An 'A'
// sub-stream is the entry's stereo stream of audio, an 'R' sub-stream the cutscene's data, and an 'M' sub-stream
// nothing that the game reads.
struct SltDescriptor
{
    char type = 0;
    uint8_t count = 0;    // 'A': the channels (2). 'R': the R sectors
    uint16_t sectors = 0; // 'A': the sectors of both channels
    uint16_t last_sector =
        0;               // 'A': the pack's sector of the last pair of sectors. 'R': the sector after the ZLIB chunk
    uint16_t frames = 0; // 'R': the cutscene's frames at 30 a second
    uint16_t start = 0;  // the sub-stream's first sector, counted from the entry's
};

// An entry of an SLT table: a stream that the game plays by its ID.
struct SltEntry
{
    uint32_t id = 0; // SltId of the stream's name
    uint32_t first_sector = 0;
    std::vector<SltDescriptor> descriptors;
    uint32_t total_sectors = 0;

    // The entry's 'A' descriptor, or null if it has none.
    const SltDescriptor* Audio() const;
};

// An SLT table: the type of its chunk, the pack's name, its entries, and the chunk's data as the file contains it.
struct SltTable
{
    uint32_t chunk_type = 0;
    std::string pack;
    std::vector<SltEntry> entries;
    std::vector<uint8_t> data;
};

// The SLT tables of the OLC file `olc`, in the file's order. `name` names the file in the errors. Throws
// xsflib::FormatError if the file is damaged, or if a table isn't version 4, has more than three descriptors in an
// entry, or has another size than its entries give.
std::vector<SltTable> ReadSltTables(std::span<const uint8_t> olc, const std::string& name);

// The ID of a stream's name: n-Space's hash of names (nspace::NameHash) modulo 0xFFFFFFFF (0x8016B8D8 in main.dol). The
// game's table of upper case (0x803C6B08) changes only the ASCII letters. The only name of a stream that the disc
// contains is "01B_BossIntro" (0x803469C0), the ID 0x3C5B46A1.
uint32_t SltId(std::string_view name);

// A level of Geist with a pack of streams: its script's path on the disc, its SLT table of chunk type 0x18, and the
// pack's path on the disc. The path is empty if the disc has no file of the pack that the table names.
struct GeistLevelPack
{
    std::string script;
    std::string pack;
    SltTable table;
};

// The levels of `game` that have a pack of streams, in the order of the levels: the levels of the game's table at
// `levels` in main.dol, in its order, then the other files "<name>/<name>.OLC" in the order of their paths in lower
// case (as the catalogue of Geist reads them, CatalogueLayout::kGeist). A level's entry in the table has 20 bytes. Its
// first word is the address of its name, and an address of 0 ends the table. A level whose pack the disc doesn't have
// is listed with an empty path. A set of test files may leave packs out. Throws xsflib::FormatError if a file is
// damaged.
std::vector<GeistLevelPack> GeistLevelPacks(const disc::GameFiles& game, uint32_t levels);

// The paths of the scripts of `game`'s levels, the OLC files "<name>/<name>.OLC", in the order of GeistLevelPacks: the
// levels of the game's table at `levels`, then the other such files. A level without a pack of streams is listed too,
// such as the menu, "mainmenu/mainmenu.OLC". Throws xsflib::FormatError if main.dol's table is damaged.
std::vector<std::string> GeistLevelScripts(const disc::GameFiles& game, uint32_t levels);

// A call of a level's script that plays, loads or controls a stream. The script machine calls the game through the
// module's wrappers, by name:
// - VNSPlayRTA(id, ...) and VNSPreloadRTA(id) play and preload an entry of the SLT tables by its ID (message 0x3004 to
//   the system 0x2D00).
// - VNSAddAudioStream(path, event, object) queues the file `Audio/<name>.adp` for the drive's audio streaming (DTK),
//   with `name` the file name in `path` without its extension (message 0x2403 to the sound system, 0x800E01FC). The
//   game sends `event` to the object when the track ends, or nothing for 0. The call returns the track's handle.
//   VNSRemoveAudioStream(handle) removes a track (0x2404), and VNSRemoveAllAudioStreams every track (0x2405).
// - VNSPlayStreamingAudio and VNSStopStreamingAudio start and stop the tracks (0x2406 and 0x2407). VNSRepeatOne,
//   VNSRepeatAll and VNSRepeatNone set the repeat mode of the tracks (0x240B to 0x240D).
// - VNSCreateTimer(milliseconds, ..., event, object) sends `event` to the object once the time has passed. The menu's
//   script removes its intro through a timer.
struct StreamCall
{
    enum class Kind : uint8_t
    {
        kPlayRta,
        kPreloadRta,
        kAddAudioStream,
        kRemoveAudioStream,
        kRemoveAllAudioStreams,
        kPlayStreamingAudio,
        kStopStreamingAudio,
        kRepeatOne,
        kRepeatAll,
        kRepeatNone,
        kCreateTimer,
    };

    Kind kind = Kind::kPlayRta;
    std::string function; // the script's function that makes the call
    uint32_t offset = 0;  // the offset of the call's word in the OLC file

    // The message whose case of the function's dispatch contains the call (see ReadStreamCalls), or none.
    std::optional<uint32_t> message;

    std::optional<uint32_t> id;      // kPlayRta and kPreloadRta: the SLT entry's ID
    std::optional<std::string> path; // kAddAudioStream: the path that it passes. kRemoveAudioStream: the path of the
                                     // track whose handle it passes
    std::optional<uint32_t> event;   // kAddAudioStream and kCreateTimer: the event that it passes
    std::optional<uint32_t> milliseconds; // kCreateTimer
};

// The calls of streams in the OLC file `olc`, in the order of the script's code. `name` names the file in the errors.
// Throws xsflib::FormatError as ReadQueueCalls does: if the file or its script module is damaged, or if the module
// isn't version 8.
//
// The reader follows each function's code in order, without its branches, as it does for the calls of the song queue.
// An argument is known where the code passes a constant or a string. The track of a call of VNSRemoveAudioStream is
// known where its function stores the handle of one call of VNSAddAudioStream in the word of the script's object that
// it passes. A function that handles messages compares the message with a constant (operation 14, sub-operation 0) and
// branches to the case's code: the word's offset plus its immediate, signed. A call belongs to the case with the last
// such target at or before it, in the same function. The menu's script, for example, adds its intro in the case of the
// level's start (0x2170BB9E), creates a timer of 500 ms with the event 0x36C759A6 in the case of the intro's end
// (0xBD6D3BC2), and removes the intro and repeats the loop in the case of that event.
std::vector<StreamCall> ReadStreamCalls(std::span<const uint8_t> olc, const std::string& name);

// The message that a call of the drive's audio streams sends to the sound system (see StreamCall): 0x2403 for
// kAddAudioStream to 0x2407 for kStopStreamingAudio, and 0x240B to 0x240D for kRepeatOne to kRepeatNone. Nothing for
// another call.
std::optional<uint32_t> GeistSoundMessage(StreamCall::Kind kind);

// The name of a track that VNSAddAudioStream adds with `path`: the file name in `path` without its folders and its
// extension, as the sound system takes it (0x80015A44, called by 0x800E01FC). "menuIntro" for
// "P:\Fear\Data\Audio\Music\menuIntro.wav".
std::string GeistTrackName(std::string_view path);

// The path on the disc of the file that the sound system opens for a track that VNSAddAudioStream adds with `path`
// (0x800E01FC): "Audio/", the track's name (GeistTrackName), and ".adp". The disc's library matches the path in any
// case. Nothing if the disc has no such file. The menu's intro opens "Audio/menuIntro.adp".
std::optional<std::string> GeistTrackFile(const disc::GameFiles& game, std::string_view path);

} // namespace ntdlib::musyx
