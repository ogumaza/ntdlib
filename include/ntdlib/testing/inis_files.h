// SPDX-License-Identifier: MIT

// Inputs for the tests of the music of iNiS's rhythm games (ntdlib/inis) and of the programs that use it: a chart in
// the layout that song.h gives, in LZ77 or in the 1OZL container, a list of `data/bgm` (inis_bgm_list.h), and code that
// contains the words of a game's row (game.h), and the words of Osu! Tatakae! Ouendan 2's stream timer in both forms
// (known_bugs.h). No game data. The chart's layout comes from the charts of Elite Beat Agents (USA): the version word,
// the byte that counts the sections at 0xAF, a section's word and byte, the count of records at 0xB5 and the records at
// 0xB9. The writers here call none of ntdlib's readers of the layouts, and the words don't come from ntdlib's table of
// code fixes.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "xsflib/bytes.h"

#include "ntdlib/inis/game.h"
#include "ntdlib/ntr/code.h"
#include "ntdlib/testing/game_words.h"
#include "ntdlib/testing/inis_bgm_list.h"
#include "ntdlib/testing/lz_literals.h"
#include "ntdlib/testing/lzo1x_literals.h"

namespace ntdlib::testing::inis_files
{

using Bytes = std::vector<uint8_t>;

// Osu! Tatakae! Ouendan 2's words of its stream player's start and the SDK's stream set-up, from the game's ARM9
// binary: `lsr r3, r3, #1` at 0x0204B95C, `lsl r7, r0, #5` at 0x0204952C and `lsreq r0, r0, #1` at 0x020494E8. They
// play inis::kStreamTimerRemainder. inis::CodeFixesOf finds them by these values.
inline constexpr std::array<ntdlib::ntr::GameWord, 3> kOuendan2TimerWords = {
    {{0x0204B95C, 0xE1A030A3}, {0x0204952C, 0xE1A07280}, {0x020494E8, 0x01A000A0}}};

// The words at the same addresses that play the fix: `mov r3, r3`, `lsl r7, r0, #4` and `lsreq r0, r0, #2`.
inline constexpr std::array<ntdlib::ntr::GameWord, 3> kOuendan2FixedTimerWords = {
    {{0x0204B95C, 0xE1A03003}, {0x0204952C, 0xE1A07200}, {0x020494E8, 0x01A00120}}};

// A record of a chart: a time in 1/60 s and a stream, or -1.
struct Record
{
    uint32_t time = 0;
    int32_t stream = 0;
};

// A decompressed chart of `version` whose byte that counts the sections is at `sections_at`, with `sections` there,
// one section of `records`, and `notes` bytes of 0x5A after the records in place of the section's notes. The header
// before `sections_at` is zeros.
inline Bytes Chart(uint32_t version, std::size_t sections_at, const std::vector<Record>& records, uint8_t sections = 1,
                   std::size_t notes = 16)
{
    Bytes chart(sections_at, 0);
    xsflib::StoreLe32(chart.data(), version);
    chart.push_back(sections);
    xsflib::AppendLe32(chart, 0x2D14); // the section's word, as in Elite Beat Agents' charts
    chart.push_back(0);
    xsflib::AppendLe32(chart, static_cast<uint32_t>(records.size()));
    for (const Record& record : records)
    {
        xsflib::AppendLe32(chart, record.time);
        xsflib::AppendLe32(chart, static_cast<uint32_t>(record.stream));
    }
    chart.insert(chart.end(), notes, 0x5A);

    return chart;
}

// A chart file of the layout of `version` with the sections' count at `sections_at`, by default Elite Beat Agents'
// (version 12, at 0xAF), compressed as that game stores it (LZ77 of literals): one record of each stream of `chain`
// with a record of -1 after each, as the games' charts have between the music's parts, a second apart.
inline Bytes ChainChart(const std::vector<int32_t>& chain, uint32_t version = 12, std::size_t sections_at = 0xAF)
{
    std::vector<Record> records;
    for (const int32_t stream : chain)
    {
        records.push_back({static_cast<uint32_t>(records.size() * 60), stream});
        records.push_back({static_cast<uint32_t>(records.size() * 60), -1});
    }

    return Lz77Literals(Chart(version, sections_at, records));
}

// `chart` in iNiS's 1OZL container, as Osu! Tatakae! Ouendan 2 stores its charts: the magic word "1OZL", the
// decompressed size and the size of the stream (little-endian words), then an LZO1X stream of literals (Lzo1xLiterals,
// lzo1x_literals.h). The layout comes from the game's charts and its reader at 0x02051ED4 to 0x02051EF8.
inline Bytes OzlChart(const Bytes& chart)
{
    const Bytes stream = Lzo1xLiterals(chart);
    Bytes out = {'1', 'O', 'Z', 'L'};
    xsflib::AppendLe32(out, static_cast<uint32_t>(chart.size()));
    xsflib::AppendLe32(out, static_cast<uint32_t>(stream.size()));
    out.insert(out.end(), stream.begin(), stream.end());

    return out;
}

using ntdlib::testing::CodeOf;

} // namespace ntdlib::testing::inis_files
