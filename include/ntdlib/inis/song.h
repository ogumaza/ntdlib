// SPDX-License-Identifier: MIT

// The music files of iNiS's rhythm games for the DS, and the songs that the games play from them. game.h gives the
// game's code that plays them.
//
// The games keep their music as streams (STRM) in the sound archive `data/sound_data.sdat`. A song is a list of those
// streams that the game plays back to back: the chain (game.h).
//
// - A chart (`data/seq/<stage>_<difficulty>.seq_`) gives a stage's chain with the stage's notes. The image stores it
//   compressed: LZ77 (type 0x10, ntdlib/disc/cx.h) in Elite Beat Agents and Osu! Tatakae! Ouendan, and 1OZL data in
//   Osu! Tatakae! Ouendan 2: a 12-byte header (the magic word "1OZL", the decompressed size and the size of the stream,
//   little-endian words) and an LZO1X stream (ntdlib/lzo1x.h). The decompressed chart starts with its version word and
//   a header of a size that the version sets. Then a byte counts the sections. Every chart of the games has one. A
//   section starts with a word and a byte, then the count of its records and the records. A record is two words: a time
//   in 1/60 s and a stream's index in the sound archive, or -1. The section's notes follow. The stage copies the stream
//   of every record that isn't -1 into the list, in order (Elite Beat Agents at 0x02059AE0). The times serve only the
//   game's play: each stream plays whole.
// - A list (`data/bgm/<name>`) is three words, the start in ms, the length in ms (-1 for none) and the count of
//   streams, then the streams' indices. The game's bgm list player plays it (game.h): the title, the menus and the
//   credits. A list named after a stage, or after the number of two stages (SS15 of SS15A and SS15B), is a preview of
//   the song select: a run of the stage's chain, 10 to 12 s long in Elite Beat Agents and Osu! Tatakae! Ouendan and 10
//   to 14.5 s in Osu! Tatakae! Ouendan 2.
//
// A game may have a chart whose records start the sound archive's sequences (Game::sequence_chart): no song plays it.
//
// A stage of the series that a player plays alone has the same chain in each difficulty, with one exception: in Osu!
// Tatakae! Ouendan 2 the chart OS15B_x has two other streams in its chain, and SongsOf gives it as a variant of OS15B.
// The stages for two players, the tutorial, the demos and a few stages for one download-play guest or for two players
// together have charts of their own. Most play the same chain as a stage, some with other runs of silent streams before
// the first sound or after the last. A stream is silent when it makes no sound (ntdlib/sdat/decode.h's StreamAudible).

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "ntdlib/inis/game.h"
#include "ntdlib/ntr/rom.h"
#include "ntdlib/sdat/formats.h"

namespace ntdlib::inis
{

// The path of the sound archive in the image's file system.
inline constexpr const char* kSoundArchivePath = "data/sound_data.sdat";

// A record of a chart.
struct ChartRecord
{
    friend bool operator==(const ChartRecord&, const ChartRecord&) = default;

    uint32_t time = 0;  // in 1/60 s
    int32_t stream = 0; // the stream's index in the sound archive, or -1
};

struct Chart
{
    uint32_t version = 0;
    std::vector<ChartRecord> records;
};

// The bytes of the header of iNiS's container: the magic word "1OZL", the decompressed size and the size of the
// stream. The LZO1X stream follows.
inline constexpr std::size_t kOzlHeaderBytes = 12;

// True if `file` starts with the magic word "1OZL" of iNiS's container.
bool IsOzl(std::span<const uint8_t> file);

// Whether `path`, a file of the image, is the chart of `game`'s sequences (Game::sequence_chart).
bool IsSequenceChart(const Game& game, const std::string& path);

// The bytes of the chart `file`, as the image stores it, decompressed: 1OZL data, CX data (ntdlib/disc/cx.h), or else
// the file itself. Throws xsflib::FormatError for data that doesn't decompress, a header cut short, a decompressed size
// over 1 MiB and an LZO1X stream that runs past the file.
std::vector<uint8_t> DecompressChart(std::span<const uint8_t> file);

// Reads the chart `file` of `game`, as the image stores it. Throws xsflib::FormatError for a chart that doesn't
// decompress, another version than the game's, a count of sections other than 1, and records past the chart's end.
Chart ReadChart(const Game& game, std::span<const uint8_t> file);

// The streams of `chart` in the order of its records, without the records of -1.
std::vector<uint32_t> ChainOf(const Chart& chart);

// The length of a list that plays until the game stops it.
inline constexpr uint32_t kUntilStopped = 0xFFFFFFFF;

struct BgmList
{
    uint32_t start_ms = 0;
    uint32_t length_ms = 0; // from the start, or kUntilStopped
    std::vector<uint32_t> streams;
};

// Reads a list of `data/bgm`. Throws xsflib::FormatError for a list whose streams run past the file's end.
BgmList ReadBgmList(std::span<const uint8_t> file);

// The bytes of a list file of `list`: the start, the length, the count of streams and the streams, each a little-endian
// word. ntdlib/testing/inis_bgm_list.h writes the same layout by hand for the tests.
std::vector<uint8_t> WriteBgmList(const BgmList& list);

// The samples of the stream `stream` of `archive`, as the game counts them: (blocks - 1) * block samples + the last
// block's samples, from the STRM header. Throws xsflib::FormatError for a stream that the archive doesn't have.
uint32_t StreamSamples(const sdat::Archive& archive, uint32_t stream);

// The loop's first sample in the chain of `list`, a list of `archive`'s streams that plays until the game stops it and
// ends on a stream with the STRM's loop: the game plays the last stream from its loop again without end. None for
// another list. Throws xsflib::FormatError for a stream that the archive doesn't have.
std::optional<uint64_t> ListLoopStart(const sdat::Archive& archive, const BgmList& list);

enum class SongKind
{
    kStage,   // the chart of a stage that a player plays alone, in its first difficulty
    kVariant, // a chart that plays no earlier song's chain (Song::same)
    kList,    // a list that isn't a preview: the title, a menu, the credits
    kPreview, // a list named after a stage: a run of the stage's chain that a set leaves out
};

struct Song
{
    std::string label; // the stage ("SS01"), the chart's name without ".seq_" for a variant, or the list's name
    std::string file;  // the path in the image's file system, such as "data/seq/SS01_e.seq_"
    SongKind kind = SongKind::kStage;
    std::string series; // the chart's series, such as "SS", "SM", "TUT" or "demo". Empty for a list
    std::string stage;  // for a variant, the stage whose song it follows. Empty where it has none

    std::vector<uint32_t> chain; // the streams in the order of play

    // For each entry of the chain, whether its stream makes no sound (sdat::StreamAudible): its samples are silence, or
    // its record volume is 0. The volume is the entry's level only with Game::entry_volume. Elite Beat Agents and Osu!
    // Tatakae! Ouendan have no stream at record volume 0.
    std::vector<bool> silent;

    // For each entry of the chain, the record volume that the game plays it at. With Game::entry_volume, the chain's
    // step sets the record volume of each entry's stream as the stream's volume. Otherwise the whole chain plays at the
    // record volume of the first entry, which the start sets.
    std::vector<uint8_t> volumes;

    // The other charts that play the same chain, by path: the same streams from the first that sounds to the last, and
    // the same volume of the first entry where that volume sets the chain's level (Game::entry_volume).
    std::vector<std::string> same;

    uint16_t sample_rate = 0; // the first stream's
    uint64_t samples = 0;     // the chain's samples (StreamSamples): what the game plays

    // For a list that plays until it's stopped and ends on a stream with the STRM's loop, the loop's first sample in
    // the chain (ListLoopStart). The stream plays from there again without end.
    std::optional<uint64_t> loop_start;
};

// The songs of `rom`, an image of `game`. The order: the lists named "title" and "menu_*", the stages of each series
// that a player plays alone (Game::stages) in the order of their names, each followed by its variants and by a list
// named "outro_" and the stage, the variants of no stage (the tutorial and the demos), the other lists, and the
// previews. A chart of a stage for two players follows the stage of the same number in the other series
// (Game::pair_stages), a chart for two players together or for a download-play guest its stage. A chart that plays the
// same chain as an earlier song joins that song (Song::same), a stage's first chart too. The variants of such a stage
// then follow the stage of that song. The chart of Game::sequence_chart plays no song and isn't read. Throws
// xsflib::FormatError for an image without the sound archive, a chart or a list that doesn't read, a stream that the
// archive doesn't have, and a chain that leaves no room for the -1 that ends the game's list.
std::vector<Song> SongsOf(const ntr::Rom& rom, const Game& game);

// The songs of `rom` as above for a game of the table (GameOf), or none.
std::vector<Song> SongsOf(const ntr::Rom& rom);

// The list that plays `song` of `rom`, an image of `game`, through the game's bgm list player: for a list, its file's
// list, unchanged; for a chart, its chain from the start until it ends ({0, kUntilStopped, chain}). The loader then
// fills the list player's list, the sample counts and the state as the stage's list builder does. Throws
// xsflib::FormatError as ReadBgmList does, and for a song whose file the image doesn't have.
BgmList ListOf(const ntr::Rom& rom, const Game& game, const Song& song);

} // namespace ntdlib::inis
