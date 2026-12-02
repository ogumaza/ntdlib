// SPDX-License-Identifier: MIT

#include "ntdlib/dse/formats.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "xsflib/binary.h"
#include "xsflib/bytes.h"

#include "common/byte_order_copy.h"
#include "common/le_writer.h"
#include "common/magic.h"
#include "ntdlib/dse/oldest.h"
#include "ntdlib/rounding.h"

namespace ntdlib::dse
{

using ntdlib::detail::HasMagic;

namespace
{

// The 8 bytes after a chunk's label, by the chunk's kind.
constexpr std::array<uint8_t, 8> kBankChunk = {0x00, 0x00, 0x15, 0x04, 0x10, 0x00, 0x00, 0x00};
constexpr std::array<uint8_t, 8> kTrackChunk = {0x00, 0x00, 0x00, 0x01, 0x04, 0xFF, 0x00, 0x00};

// A song chunk's header, whose size field holds 0xFFFFFFB0.
constexpr std::array<uint8_t, 16> kSongChunk = {'s',  'o',  'n',  'g',  0x00, 0x00, 0x00, 0x01,
                                                0x10, 0xFF, 0x00, 0x00, 0xB0, 0xFF, 0xFF, 0xFF};

// The arguments of the commands from 0x90 on, by the code less 0x90. -1 marks a code that the driver takes as invalid.
// The lengths are those that the driver's handler of each command reads. The table of the handlers is at 0x020B0B90 in
// the ARM9 of Explorers of Sky's North American release.
constexpr std::array<int8_t, 0x70> kCommandArguments = {
    0, 1,  1,  2,  3,  1,  -1, -1, 0,  0,  -1, -1, 1,  0,  0,  -1, // 0x90
    1, 1,  -1, -1, 1,  1,  -1, -1, 2,  1,  1,  1,  1,  -1, -1, 3,  // 0xA0
    0, 1,  1,  1,  2,  1,  1,  -1, -1, -1, -1, -1, 1,  -1, 1,  1,  // 0xB0
    0, -1, -1, 1,  -1, -1, -1, -1, -1, -1, -1, 2,  -1, -1, -1, -1, // 0xC0
    1, 1,  1,  2,  3,  2,  2,  2,  2,  -1, -1, 1,  5,  4,  -1, 1,  // 0xD0
    1, 1,  3,  1,  5,  4,  -1, 1,  1,  1,  3,  -1, 5,  4,  -1, 1,  // 0xE0
    5, 4,  2,  3,  -1, -1, 1,  -1, 2,  -1, -1, -1, -1, -1, -1, -1, // 0xF0
};

template <std::size_t N>
std::array<uint8_t, N> Take(const xsflib::Reader& r, std::size_t at)
{
    std::array<uint8_t, N> out{};
    std::ranges::copy(r.Sub(at, N), out.begin());
    return out;
}

// Checks a chunk's label and the 8 bytes after it at `at`, and gives the size of what follows.
uint32_t ChunkSize(const xsflib::Reader& r, std::size_t at, const char* label, const std::array<uint8_t, 8>& kind)
{
    const std::span<const uint8_t> head = r.Sub(at, 16);
    if (!HasMagic(head, label))
    {
        throw xsflib::FormatError(std::string("the file has no ") + label + " chunk where one belongs");
    }
    if (!std::ranges::equal(head.subspan(4, 8), kind))
    {
        throw xsflib::FormatError(std::string("the ") + label + " chunk's header isn't one that the file's kind has");
    }

    return xsflib::LoadLe32(&head[12]);
}

// Checks the magic word and the version, and gives the file's size.
void CheckHeader(const xsflib::Reader& r, const char* magic)
{
    if (!HasMagic(r.Sub(0, 4), magic))
    {
        throw xsflib::FormatError(std::string("not a DSE ") + magic + " file");
    }
    if (r.U16(0x0C) != kVersion)
    {
        throw xsflib::FormatError("the file's version isn't 0x415");
    }
}

// Whether the bank of sound effects of `r` has the second layout (UnsupportedLayout): no seq chunk at 0x40, but a table
// of offsets there whose first entry gives a sequence's settings and then a track chunk or an eoc chunk. A bank whose
// slots are all empty ends after its table, padded to 16 bytes.
bool IsSecondLayout(const xsflib::Reader& r)
{
    constexpr std::size_t kTable = 0x40;
    if (r.Size() < kTable + 4 || HasMagic(r.Sub(kTable, 4), "seq "))
    {
        return false;
    }

    const std::size_t slots = r.U16(0x30);
    const std::size_t table_end = kTable + 2 * slots;
    if (slots == 0 || table_end > r.Size())
    {
        return false;
    }
    for (std::size_t i = 0; i < slots; i++)
    {
        const std::size_t offset = r.U16(kTable + 2 * i);
        if (offset == 0)
        {
            continue;
        }

        const std::size_t chunk = offset + SequenceInfo::kSize;
        if (offset < table_end || chunk + 4 > r.Size())
        {
            return false;
        }
        const std::span<const uint8_t> label = r.Sub(chunk, 4);
        return HasMagic(label, "trk ") || HasMagic(label, "eoc ");
    }

    return r.Size() == AlignUp(table_end, 16);
}

// Reads a track chunk at `at`, and gives the place after it and its padding. The events can run on into the padding.
Track ReadTrack(const xsflib::Reader& r, std::size_t at, std::size_t& next)
{
    const uint32_t size = ChunkSize(r, at, "trk ", kTrackChunk);
    const std::size_t start = at + 16;
    const std::size_t end = start + r.Sub(start, size).size();
    if (size < 4)
    {
        throw xsflib::FormatError("a track chunk is shorter than its preamble");
    }
    const std::size_t padded = std::min(AlignUp(end, 4), r.Size());

    Track track{.number = r.U8(start), .channel = r.U8(start + 1), .reserved = {r.U8(start + 2), r.U8(start + 3)}};
    std::size_t place = start + 4;
    while (true)
    {
        if (place >= padded)
        {
            // A track can fill its chunk without an end. The driver then reads on past the chunk.
            if (place == end && !track.events.empty())
            {
                break;
            }
            throw xsflib::FormatError("a track has no end");
        }

        const uint8_t code = r.U8(place);
        const int arguments = ArgumentBytes(code, place + 1 < padded ? r.U8(place + 1) : 0);
        const std::size_t count = static_cast<std::size_t>(std::max(arguments, 0));
        if (place + 1 + count > padded)
        {
            throw xsflib::FormatError("a track has no end");
        }

        const std::span<const uint8_t> args = r.Sub(place + 1, count);
        track.events.push_back({code, {args.begin(), args.end()}});
        place += 1 + count;
        if (code == kEndTrack || arguments < 0)
        {
            break;
        }
    }

    if (place > end)
    {
        if (place != end + 1 || track.events.back().code != kEndTrack || !track.events.back().arguments.empty())
        {
            throw xsflib::FormatError("a track's events run past its chunk");
        }
        track.end_in_padding = true;
    }
    else
    {
        const std::span<const uint8_t> unread = r.Sub(place, end - place);
        track.unread.assign(unread.begin(), unread.end());
    }

    next = AlignUp(end, 4);
    return track;
}

using Writer = ntdlib::detail::LeWriter;

// Writes a chunk's header, and gives the place of its size.
std::size_t ChunkHeader(Writer& w, const char* label, const std::array<uint8_t, 8>& kind)
{
    w.Bytes({reinterpret_cast<const uint8_t*>(label), 4});
    w.Bytes(kind);
    const std::size_t size_at = w.Size();
    w.U32(0);
    return size_at;
}

void WriteTrack(Writer& w, const Track& track)
{
    const std::size_t size_at = ChunkHeader(w, "trk ", kTrackChunk);
    const std::size_t start = w.Size();
    w.U8(track.number);
    w.U8(track.channel);
    w.Bytes(track.reserved);
    for (const Event& event : track.events)
    {
        w.U8(event.code);
        w.Bytes(event.arguments);
    }
    w.Bytes(track.unread);

    // A last event that is in the padding stays there while the chunk's size leaves room for it before the next
    // multiple of 4.
    std::size_t size = w.Size() - start;
    if (track.end_in_padding && track.unread.empty() && size % 4 != 1)
    {
        size--;
    }
    w.Put32(size_at, static_cast<uint32_t>(size));
    w.Pad(4, {}, kEndTrack);
}

void WriteEnd(Writer& w, const char* label, const std::array<uint8_t, 8>& kind)
{
    ChunkHeader(w, label, kind);
}

// Reads a table of `slots` 16-bit offsets at `base`, each to an entry of the chunk that ends at `end`.
std::vector<uint16_t> ReadOffsets(const xsflib::Reader& r, std::size_t base, std::size_t slots, std::size_t end)
{
    std::vector<uint16_t> offsets;
    for (std::size_t i = 0; i < slots; i++)
    {
        const uint16_t offset = r.U16(base + 2 * i);
        if (offset != 0 && (offset < 2 * slots || base + offset > end))
        {
            throw xsflib::FormatError("a table names an entry outside its chunk");
        }
        offsets.push_back(offset);
    }

    return offsets;
}

// Reads a chunk's track chunks from `at` until another label, and gives the place after them.
std::vector<Track> ReadTracks(const xsflib::Reader& r, std::size_t& at)
{
    std::vector<Track> tracks;
    while (at + 4 <= r.Size() && HasMagic(r.Sub(at, 4), "trk "))
    {
        tracks.push_back(ReadTrack(r, at, at));
    }

    return tracks;
}

RecordTable ReadRecords(const xsflib::Reader& r, std::size_t base, std::size_t end)
{
    // The table runs to the first record. Each record runs to the next, and the last to the chunk's end.
    RecordTable table;
    std::size_t first = end - base;
    uint16_t last = 0;
    std::vector<uint16_t> offsets;
    for (std::size_t i = 0; 2 * i < first; i++)
    {
        const uint16_t offset = r.U16(base + 2 * i);
        if (offset != 0)
        {
            if (offset < 2 * (i + 1) || base + offset > end || offset <= last)
            {
                throw xsflib::FormatError("a table of records isn't in the order of its records");
            }
            first = std::min<std::size_t>(first, offset);
            last = offset;
        }
        offsets.push_back(offset);
    }

    for (std::size_t i = 0; i < offsets.size(); i++)
    {
        if (offsets[i] == 0)
        {
            table.slots.emplace_back();
            continue;
        }

        std::size_t next = end - base;
        for (std::size_t j = i + 1; j < offsets.size(); j++)
        {
            if (offsets[j] != 0)
            {
                next = offsets[j];
                break;
            }
        }
        const std::span<const uint8_t> record = r.Sub(base + offsets[i], next - offsets[i]);
        table.slots.emplace_back(std::vector<uint8_t>(record.begin(), record.end()));
    }

    return table;
}

void WriteRecords(Writer& w, const char* label, const RecordTable& table)
{
    const std::size_t size_at = ChunkHeader(w, label, kBankChunk);
    const std::size_t base = w.Size();
    for (std::size_t i = 0; i < table.slots.size(); i++)
    {
        w.U16(0);
    }
    for (std::size_t i = 0; i < table.slots.size(); i++)
    {
        if (table.slots[i])
        {
            w.Put16(base + 2 * i, static_cast<uint32_t>(w.Size() - base));
            w.Bytes(*table.slots[i]);
        }
    }
    w.Put32(size_at, static_cast<uint32_t>(w.Size() - base));
    w.Pad(16, {}, 0);
}

using detail::ByteOrderCopy;

// The walk of a big-endian file under LittleEndian reads its fields through a ByteOrderCopy, at the places of the
// little-endian files, which the readers above read.

// Whether the 4 bytes at `at` are `label`. A label is the same in both byte orders, and the walk doesn't mark it.
bool LabelIs(const ByteOrderCopy& layout, std::size_t at, const char* label)
{
    return at <= layout.Size() && layout.Size() - at >= 4 && HasMagic(layout.Input().subspan(at), label);
}

// A value that keeps its place in both byte orders, as the little-endian readers read it.
uint16_t Le16(ByteOrderCopy& layout, std::size_t at)
{
    return xsflib::LoadLe16(layout.Bytes(at, 2).data());
}

// A chunk's header at `at`: the two 16-bit fields after its label and its size. Gives the size.
uint32_t Chunk(ByteOrderCopy& layout, std::size_t at)
{
    layout.U16(at + 4);
    layout.U16(at + 6);

    return layout.U32(at + 12);
}

// The fields of a header that every kind has: 4 zero bytes, the size, the version and the id.
void LayOutHeader(ByteOrderCopy& layout)
{
    layout.U32(0x04);
    layout.U32(0x08);
    layout.U16(0x0C);
    layout.U16(0x0E);
}

// A song's or a sound effect's settings at `at` (SequenceInfo).
void LayOutSettings(ByteOrderCopy& layout, std::size_t at)
{
    for (const std::size_t field : {0x00, 0x02, 0x10, 0x12, 0x14, 0x16})
    {
        layout.U16(at + field);
    }
}

// The track chunks from `at` on, and the eoc chunk after them. Gives the place after the eoc chunk.
std::size_t LayOutTracks(ByteOrderCopy& layout, std::size_t at)
{
    while (LabelIs(layout, at, "trk "))
    {
        const uint32_t size = Chunk(layout, at);
        at = AlignUp(at + 16 + std::min<std::size_t>(size, layout.Size() - at - 16), 4);
    }
    if (LabelIs(layout, at, "eoc "))
    {
        Chunk(layout, at);
        at += 16;
    }

    return at;
}

// A table of `slots` 16-bit offsets at `base`. Gives the offsets.
std::vector<uint16_t> LayOutOffsets(ByteOrderCopy& layout, std::size_t base, std::size_t slots)
{
    std::vector<uint16_t> offsets;
    for (std::size_t i = 0; i < slots; i++)
    {
        offsets.push_back(layout.U16(base + 2 * i));
    }

    return offsets;
}

void LayOutSong(ByteOrderCopy& layout)
{
    layout.U16(0x30);
    layout.U16(0x32);
    Chunk(layout, Song::kHeaderSize);
    LayOutSettings(layout, Song::kHeaderSize + 16);
    LayOutTracks(layout, Song::kHeaderSize + 16 + SequenceInfo::kSize);
}

// A program at `at`: its number, its LFOs and its splits. The counts of its splits and of its LFOs are single bytes.
void LayOutProgram(ByteOrderCopy& layout, std::size_t at)
{
    layout.U16(at);
    const std::size_t splits = Le16(layout, at + 2);
    const std::size_t lfos = layout.U8(at + 0x0B);
    std::size_t p = at + 0x10;
    for (std::size_t i = 0; i < lfos; i++, p += 0x10)
    {
        layout.U32(p + 4);
        layout.U16(p + 8);
        layout.U16(p + 0x0A);
        layout.U16(p + 0x0C);
    }
    p += 0x10;
    for (std::size_t i = 0; i < splits; i++, p += SplitView::kSize)
    {
        layout.U16(p + SplitView::kWave);
        layout.U16(p + SplitView::kTuning);
    }
}

void LayOutWaveBank(ByteOrderCopy& layout)
{
    layout.U32(0x3C);
    layout.U16(0x44);
    const std::size_t waves = layout.U16(0x46);
    const std::size_t programs = layout.U16(0x48);
    layout.U32(0x4C);

    bool samples = false;
    for (std::size_t at = WaveBank::kHeaderSize; at < layout.Size();)
    {
        const bool end = LabelIs(layout, at, "eod ");
        const std::size_t base = at + 16;
        const uint32_t size = Chunk(layout, at);
        if (end)
        {
            break;
        }

        if (LabelIs(layout, at, "wavi"))
        {
            for (const uint16_t offset : LayOutOffsets(layout, base, waves))
            {
                if (offset != 0)
                {
                    // The wave's number at 0x02 is little-endian in both forms.
                    for (const std::size_t field : {0x04, 0x10, 0x12})
                    {
                        layout.U16(base + offset + field);
                    }

                    for (const std::size_t field : {0x20, 0x24, 0x28, 0x2C})
                    {
                        layout.U32(base + offset + field);
                    }
                }
            }
        }
        else if (LabelIs(layout, at, "prgi"))
        {
            for (const uint16_t offset : LayOutOffsets(layout, base, programs))
            {
                if (offset != 0)
                {
                    LayOutProgram(layout, base + offset);
                }
            }
        }

        samples = samples || LabelIs(layout, at, "pcmd");
        at = AlignUp(base + std::min<std::size_t>(size, layout.Size() - base), 16);
    }

    // A bank without samples gives its main bank's id at 0x40, in 16 bits.
    if (samples)
    {
        layout.U32(0x40);
    }
    else
    {
        layout.U16(0x40);
    }
}

// A table of records at `base`, up to `end` (ReadRecords). Each record of a bnkl chunk contains the number of its bank
// ids in its first 2 bytes, little-endian in both forms, then 2 bytes and the ids (SoundEffects::BankIds).
void LayOutRecords(ByteOrderCopy& layout, std::size_t base, std::size_t end, bool bank_ids)
{
    std::vector<std::size_t> offsets;
    std::size_t first = end - base;
    for (std::size_t i = 0; 2 * i < first; i++)
    {
        const uint16_t offset = layout.U16(base + 2 * i);
        if (offset != 0)
        {
            first = std::min<std::size_t>(first, offset);
            offsets.push_back(offset);
        }
    }

    if (!bank_ids)
    {
        return;
    }
    for (std::size_t r = 0; r < offsets.size(); r++)
    {
        // A record runs to the next one, and the last to the chunk's end. The reader refuses a table out of order.
        const std::size_t record_end = r + 1 < offsets.size() ? offsets[r + 1] : end - base;
        const std::size_t count = Le16(layout, base + offsets[r]);
        for (std::size_t i = 0; i < count && offsets[r] + 4 + 2 * i + 2 <= record_end; i++)
        {
            layout.U16(base + offsets[r] + 4 + 2 * i);
        }
    }
}

void LayOutSoundEffects(ByteOrderCopy& layout)
{
    const std::size_t slots = layout.U16(0x30);
    if (!LabelIs(layout, SoundEffects::kHeaderSize, "seq "))
    {
        // The second layout: the offsets count from the file's start.
        for (const uint16_t offset : LayOutOffsets(layout, SoundEffects::kHeaderSize, slots))
        {
            if (offset != 0)
            {
                LayOutSettings(layout, offset);
                LayOutTracks(layout, offset + SequenceInfo::kSize);
            }
        }
        return;
    }

    for (std::size_t at = SoundEffects::kHeaderSize; at < layout.Size();)
    {
        const bool end = LabelIs(layout, at, "eod ");
        const std::size_t base = at + 16;
        const uint32_t size = Chunk(layout, at);
        const std::size_t chunk_end = base + std::min<std::size_t>(size, layout.Size() - base);
        if (end)
        {
            break;
        }

        if (LabelIs(layout, at, "seq "))
        {
            for (const uint16_t offset : LayOutOffsets(layout, base, slots))
            {
                if (offset != 0)
                {
                    LayOutSettings(layout, base + offset);
                    LayOutTracks(layout, base + offset + SequenceInfo::kSize);
                }
            }
        }
        else if (LabelIs(layout, at, "mcrl") || LabelIs(layout, at, "bnkl"))
        {
            LayOutRecords(layout, base, chunk_end, LabelIs(layout, at, "bnkl"));
        }
        at = AlignUp(chunk_end, 16);
    }
}

} // namespace

std::optional<DspWaveHeader> DspWaveHeaderAt(std::span<const uint8_t> samples, uint32_t position)
{
    if (samples.size() < DspWaveHeader::kSize || position > samples.size() - DspWaveHeader::kSize)
    {
        return std::nullopt;
    }

    const uint8_t* h = samples.data() + position;
    const auto s16 = [h](std::size_t at)
    {
        return static_cast<int16_t>(xsflib::LoadBe16(h + at));
    };
    DspWaveHeader header{.samples = xsflib::LoadBe32(h),
                         .nibbles = xsflib::LoadBe32(h + 0x04),
                         .rate = xsflib::LoadBe32(h + 0x08),
                         .loops = xsflib::LoadBe16(h + 0x0C) != 0,
                         .format = xsflib::LoadBe16(h + 0x0E),
                         .loop_start = xsflib::LoadBe32(h + 0x10),
                         .end = xsflib::LoadBe32(h + 0x14),
                         .current = xsflib::LoadBe32(h + 0x18),
                         .gain = xsflib::LoadBe16(h + 0x3C),
                         .pred_scale = h[0x3F],
                         .hist1 = s16(0x40),
                         .hist2 = s16(0x42),
                         .loop_pred_scale = h[0x45],
                         .loop_hist1 = s16(0x46),
                         .loop_hist2 = s16(0x48)};
    for (std::size_t i = 0; i < header.coefs.size(); i++)
    {
        header.coefs[i] = s16(0x1C + 2 * i);
    }

    return header;
}

bool IsBigEndian(std::span<const uint8_t> file)
{
    if (file.size() < 0x10 || xsflib::LoadBe16(&file[0x0C]) != kVersion)
    {
        return false;
    }

    return HasMagic(file, "smdb") || HasMagic(file, "swdb") || HasMagic(file, "sedb");
}

bool IsBigEndianSong(std::span<const uint8_t> file)
{
    return HasMagic(file, "smdb");
}

std::vector<uint8_t> LittleEndian(std::span<const uint8_t> file)
{
    if (!IsBigEndian(file))
    {
        throw xsflib::FormatError("not a big-endian DSE file");
    }

    ByteOrderCopy layout(file, true, false);
    LayOutHeader(layout);

    // The magic word's second letter gives the kind: m, w or e.
    if (file[1] == 'm')
    {
        LayOutSong(layout);
    }
    else if (file[1] == 'w')
    {
        LayOutWaveBank(layout);
    }
    else
    {
        LayOutSoundEffects(layout);
    }

    std::vector<uint8_t> bytes = layout.Take();
    bytes[3] = 'l';

    return bytes;
}

int ArgumentBytes(uint8_t code, uint8_t next)
{
    if (code < 0x80)
    {
        return 1 + (next >> 6);
    }
    if (code < 0x90)
    {
        return 0;
    }

    return kCommandArguments[code - 0x90];
}

uint16_t SequenceInfo::TicksPerQuarter() const
{
    return xsflib::LoadLe16(&bytes[2]);
}

uint8_t SequenceInfo::TrackCount() const
{
    return bytes[6];
}

uint8_t SequenceInfo::ChannelCount() const
{
    return bytes[7];
}

void SequenceInfo::SetTicksPerQuarter(uint16_t ticks)
{
    xsflib::StoreLe16(&bytes[2], ticks);
}

void SequenceInfo::SetTrackCount(uint8_t count)
{
    bytes[6] = count;
}

void SequenceInfo::SetChannelCount(uint8_t count)
{
    bytes[7] = count;
}

Song Song::Parse(std::span<const uint8_t> file)
{
    if (IsBigEndian(file))
    {
        Song song = Parse(LittleEndian(file));
        song.byte_order = ByteOrder::kBig;
        return song;
    }
    if (IsOldestVersion(file))
    {
        return Parse(Upgraded(file));
    }
    const xsflib::Reader r(file);
    CheckHeader(r, "smdl");

    Song song;
    song.header = Take<kHeaderSize>(r, 0);
    if (!std::ranges::equal(r.Sub(kHeaderSize, 16), kSongChunk))
    {
        throw xsflib::FormatError("the file has no song chunk where one belongs");
    }
    song.info.bytes = Take<SequenceInfo::kSize>(r, kHeaderSize + 16);

    std::size_t at = kHeaderSize + 16 + SequenceInfo::kSize;
    song.tracks = ReadTracks(r, at);
    if (ChunkSize(r, at, "eoc ", kTrackChunk) != 0 || at + 16 != file.size())
    {
        throw xsflib::FormatError("the song doesn't end with its eoc chunk");
    }

    return song;
}

std::vector<uint8_t> Song::Write() const
{
    Writer w;
    w.Bytes(header);
    w.Bytes(kSongChunk);
    w.Bytes(info.bytes);
    for (const Track& track : tracks)
    {
        WriteTrack(w, track);
    }
    WriteEnd(w, "eoc ", kTrackChunk);
    w.Put32(0x08, static_cast<uint32_t>(w.Size()));
    return w.Take();
}

uint16_t WaveInfo::Id() const
{
    return xsflib::LoadLe16(&bytes[0x02]);
}

uint16_t WaveInfo::Format() const
{
    return xsflib::LoadLe16(&bytes[0x12]);
}

bool WaveInfo::Loops() const
{
    return bytes[0x15] != 0;
}

uint32_t WaveInfo::SampleRate() const
{
    return xsflib::LoadLe32(&bytes[0x20]);
}

uint32_t WaveInfo::SamplePosition() const
{
    return xsflib::LoadLe32(&bytes[0x24]);
}

uint32_t WaveInfo::LoopStart() const
{
    return xsflib::LoadLe32(&bytes[0x28]);
}

uint32_t WaveInfo::LoopLength() const
{
    return xsflib::LoadLe32(&bytes[0x2C]);
}

void WaveInfo::SetId(uint16_t id)
{
    xsflib::StoreLe16(&bytes[0x02], id);
}

void WaveInfo::SetFormat(uint16_t format)
{
    xsflib::StoreLe16(&bytes[0x12], format);
}

void WaveInfo::SetLoops(bool loops)
{
    bytes[0x15] = loops ? 1 : 0;
}

void WaveInfo::SetSampleRate(uint32_t rate)
{
    xsflib::StoreLe32(&bytes[0x20], rate);
}

void WaveInfo::SetSamplePosition(uint32_t position)
{
    xsflib::StoreLe32(&bytes[0x24], position);
}

void WaveInfo::SetLoopStart(uint32_t start)
{
    xsflib::StoreLe32(&bytes[0x28], start);
}

void WaveInfo::SetLoopLength(uint32_t length)
{
    xsflib::StoreLe32(&bytes[0x2C], length);
}

uint16_t Program::Id() const
{
    return xsflib::LoadLe16(&header[0x00]);
}

std::vector<uint8_t> Program::Bytes() const
{
    std::vector<uint8_t> bytes(header.begin(), header.end());
    for (const auto& lfo : lfos)
    {
        bytes.insert(bytes.end(), lfo.begin(), lfo.end());
    }
    bytes.insert(bytes.end(), filler.begin(), filler.end());
    for (const auto& split : splits)
    {
        bytes.insert(bytes.end(), split.begin(), split.end());
    }
    return bytes;
}

WaveBank WaveBank::Parse(std::span<const uint8_t> file)
{
    if (IsBigEndian(file))
    {
        WaveBank bank = Parse(LittleEndian(file));
        bank.byte_order = ByteOrder::kBig;
        bank.wave_coding = WaveCoding::kDspAdpcm;
        return bank;
    }
    if (IsOldestVersion(file))
    {
        return Parse(Upgraded(file));
    }
    const xsflib::Reader r(file);
    CheckHeader(r, "swdl");

    WaveBank bank;
    bank.header = Take<kHeaderSize>(r, 0);

    // The waves' parameters, in the order of their numbers.
    std::size_t at = kHeaderSize;
    const uint32_t wavi_size = ChunkSize(r, at, "wavi", kBankChunk);
    std::size_t base = at + 16;
    std::size_t end = base + r.Sub(base, wavi_size).size();
    for (const uint16_t offset : ReadOffsets(r, base, r.U16(0x46), end))
    {
        if (offset == 0)
        {
            bank.waves.emplace_back();
            continue;
        }

        WaveInfo wave{Take<WaveInfo::kSize>(r, base + offset)};
        if (wave.Id() != bank.waves.size())
        {
            throw xsflib::FormatError("a wave's slot isn't its number");
        }
        bank.waves.push_back(wave);
    }
    at = AlignUp(end, 16);

    if (HasMagic(r.Sub(at, 4), "prgi"))
    {
        Instruments instruments;
        const uint32_t prgi_size = ChunkSize(r, at, "prgi", kBankChunk);
        base = at + 16;
        end = base + r.Sub(base, prgi_size).size();
        for (const uint16_t offset : ReadOffsets(r, base, r.U16(0x48), end))
        {
            if (offset == 0)
            {
                instruments.programs.emplace_back();
                continue;
            }

            Program program;
            std::size_t p = base + offset;
            program.header = Take<0x10>(r, p);
            if (program.Id() != instruments.programs.size())
            {
                throw xsflib::FormatError("a program's slot isn't its number");
            }
            const std::size_t splits = xsflib::LoadLe16(&program.header[0x02]);
            const std::size_t lfos = program.header[0x0B];
            p += 0x10;
            for (std::size_t i = 0; i < lfos; i++, p += 0x10)
            {
                program.lfos.push_back(Take<0x10>(r, p));
            }
            program.filler = Take<0x10>(r, p);
            p += 0x10;
            for (std::size_t i = 0; i < splits; i++, p += 0x30)
            {
                program.splits.push_back(Take<0x30>(r, p));
            }
            if (p > end)
            {
                throw xsflib::FormatError("a program runs past its chunk");
            }
            instruments.programs.push_back(std::move(program));
        }
        at = AlignUp(end, 16);

        const uint32_t kgrp_size = ChunkSize(r, at, "kgrp", kBankChunk);
        base = at + 16;
        for (std::size_t i = 0; i + 8 <= kgrp_size; i += 8)
        {
            instruments.key_groups.push_back(Take<8>(r, base + i));
        }
        end = base + r.Sub(base, kgrp_size).size();
        const std::span<const uint8_t> pad = r.Sub(end, std::min(AlignUp(end, 16), r.Size()) - end);
        instruments.after_key_groups.assign(pad.begin(), pad.end());
        at = AlignUp(end, 16);
        bank.instruments = std::move(instruments);
    }

    if (HasMagic(r.Sub(at, 4), "pcmd"))
    {
        const uint32_t pcmd_size = ChunkSize(r, at, "pcmd", kBankChunk);
        const std::span<const uint8_t> samples = r.Sub(at + 16, pcmd_size);
        bank.samples.emplace(samples.begin(), samples.end());
        end = at + 16 + samples.size();
        const std::span<const uint8_t> pad = r.Sub(end, std::min(AlignUp(end, 16), r.Size()) - end);
        bank.after_samples.assign(pad.begin(), pad.end());
        at = AlignUp(end, 16);
    }

    if (ChunkSize(r, at, "eod ", kBankChunk) != 0 || at + 16 != file.size())
    {
        throw xsflib::FormatError("the bank doesn't end with its eod chunk");
    }

    return bank;
}

std::vector<uint8_t> WaveBank::Write() const
{
    Writer w;
    w.Bytes(header);

    // The table's slots, padded to 16 bytes with 0xAA, then the entries in the order of their numbers.
    std::size_t size_at = ChunkHeader(w, "wavi", kBankChunk);
    std::size_t base = w.Size();
    for (std::size_t i = 0; i < waves.size(); i++)
    {
        w.U16(0);
    }
    w.Pad(16, {}, 0xAA);
    for (std::size_t i = 0; i < waves.size(); i++)
    {
        if (waves[i])
        {
            w.Put16(base + 2 * i, static_cast<uint32_t>(w.Size() - base));
            w.Bytes(waves[i]->bytes);
        }
    }
    const std::size_t wavi_size = w.Size() - base;
    w.Put32(size_at, static_cast<uint32_t>(wavi_size));
    w.Pad(16, {}, 0);

    if (instruments)
    {
        // The table's slots, padded to 16 bytes with zeros, then the programs.
        size_at = ChunkHeader(w, "prgi", kBankChunk);
        base = w.Size();
        for (std::size_t i = 0; i < instruments->programs.size(); i++)
        {
            w.U16(0);
        }
        w.Pad(16, {}, 0);
        for (std::size_t i = 0; i < instruments->programs.size(); i++)
        {
            const std::optional<Program>& program = instruments->programs[i];
            if (!program)
            {
                continue;
            }

            w.Put16(base + 2 * i, static_cast<uint32_t>(w.Size() - base));
            std::array<uint8_t, 0x10> head = program->header;
            head[0x02] = static_cast<uint8_t>(program->splits.size());
            head[0x03] = static_cast<uint8_t>(program->splits.size() >> 8);
            head[0x0B] = static_cast<uint8_t>(program->lfos.size());
            w.Bytes(head);
            for (const std::array<uint8_t, 0x10>& lfo : program->lfos)
            {
                w.Bytes(lfo);
            }
            w.Bytes(program->filler);
            for (const std::array<uint8_t, 0x30>& split : program->splits)
            {
                w.Bytes(split);
            }
        }
        w.Put32(size_at, static_cast<uint32_t>(w.Size() - base));
        w.Pad(16, {}, 0);

        size_at = ChunkHeader(w, "kgrp", kBankChunk);
        base = w.Size();
        for (const std::array<uint8_t, 8>& group : instruments->key_groups)
        {
            w.Bytes(group);
        }
        w.Put32(size_at, static_cast<uint32_t>(w.Size() - base));
        w.Pad(16, instruments->after_key_groups, 0);
    }

    if (samples)
    {
        size_at = ChunkHeader(w, "pcmd", kBankChunk);
        w.Bytes(*samples);
        w.Put32(size_at, static_cast<uint32_t>(samples->size()));
        w.Pad(16, after_samples, 0);
    }

    WriteEnd(w, "eod ", kBankChunk);
    w.Put32(0x08, static_cast<uint32_t>(w.Size()));
    if (samples && xsflib::LoadLe32(&header[0x40]) != 0)
    {
        w.Put32(0x40, static_cast<uint32_t>(samples->size()));
    }
    w.Put16(0x46, static_cast<uint32_t>(waves.size()));
    if (instruments)
    {
        w.Put16(0x48, static_cast<uint32_t>(instruments->programs.size()));
    }
    if (xsflib::LoadLe32(&header[0x4C]) != kNoWaviSize)
    {
        w.Put32(0x4C, static_cast<uint32_t>(wavi_size));
    }
    return w.Take();
}

SoundEffects SoundEffects::Parse(std::span<const uint8_t> file)
{
    if (IsBigEndian(file))
    {
        SoundEffects effects = Parse(LittleEndian(file));
        effects.byte_order = ByteOrder::kBig;
        return effects;
    }
    const xsflib::Reader r(file);
    CheckHeader(r, "sedl");
    if (IsSecondLayout(r))
    {
        throw UnsupportedLayout("the layout without a seq chunk isn't supported");
    }

    SoundEffects effects;
    effects.header = Take<kHeaderSize>(r, 0);

    // The table's slots, then the sequences in their order. Each sequence holds its settings, its tracks and an eoc
    // chunk.
    std::size_t at = kHeaderSize;
    const uint32_t seq_size = ChunkSize(r, at, "seq ", kBankChunk);
    std::size_t base = at + 16;
    std::size_t end = base + r.Sub(base, seq_size).size();
    std::size_t last = 0;
    for (const uint16_t offset : ReadOffsets(r, base, r.U16(0x30), end))
    {
        if (offset == 0)
        {
            effects.sequences.emplace_back();
            continue;
        }
        if (offset < last)
        {
            throw xsflib::FormatError("the sequences aren't in the order of their slots");
        }

        EffectSequence sequence;
        sequence.info.bytes = Take<SequenceInfo::kSize>(r, base + offset);
        std::size_t p = base + offset + SequenceInfo::kSize;
        sequence.tracks = ReadTracks(r, p);
        if (ChunkSize(r, p, "eoc ", kTrackChunk) != 0 || p + 16 > end)
        {
            throw xsflib::FormatError("a sound effect doesn't end with its eoc chunk");
        }
        last = p + 16 - base;
        effects.sequences.push_back(std::move(sequence));
    }
    at = AlignUp(end, 16);

    const uint32_t mcrl_size = ChunkSize(r, at, "mcrl", kBankChunk);
    effects.macros = ReadRecords(r, at + 16, at + 16 + r.Sub(at + 16, mcrl_size).size());
    at = AlignUp(at + 16 + mcrl_size, 16);

    const uint32_t bnkl_size = ChunkSize(r, at, "bnkl", kBankChunk);
    effects.bank_lists = ReadRecords(r, at + 16, at + 16 + r.Sub(at + 16, bnkl_size).size());
    at = AlignUp(at + 16 + bnkl_size, 16);

    if (ChunkSize(r, at, "eod ", kBankChunk) != 0 || at + 16 != file.size())
    {
        throw xsflib::FormatError("the bank doesn't end with its eod chunk");
    }

    return effects;
}

std::vector<uint8_t> SoundEffects::Write() const
{
    Writer w;
    w.Bytes(header);

    // The table's slots, padded to 16 bytes with zeros, then the sequences.
    const std::size_t size_at = ChunkHeader(w, "seq ", kBankChunk);
    const std::size_t base = w.Size();
    for (std::size_t i = 0; i < sequences.size(); i++)
    {
        w.U16(0);
    }
    w.Pad(16, {}, 0);
    for (std::size_t i = 0; i < sequences.size(); i++)
    {
        if (!sequences[i])
        {
            continue;
        }

        w.Put16(base + 2 * i, static_cast<uint32_t>(w.Size() - base));
        w.Bytes(sequences[i]->info.bytes);
        for (const Track& track : sequences[i]->tracks)
        {
            WriteTrack(w, track);
        }
        WriteEnd(w, "eoc ", kTrackChunk);
    }
    w.Put32(size_at, static_cast<uint32_t>(w.Size() - base));
    w.Pad(16, {}, 0);

    WriteRecords(w, "mcrl", macros);
    WriteRecords(w, "bnkl", bank_lists);
    WriteEnd(w, "eod ", kBankChunk);
    w.Put32(0x08, static_cast<uint32_t>(w.Size()));
    w.Put16(0x30, static_cast<uint32_t>(sequences.size()));
    return w.Take();
}

std::vector<uint16_t> SoundEffects::BankIds(std::size_t effect) const
{
    std::vector<uint16_t> ids;
    if (effect >= bank_lists.slots.size() || !bank_lists.slots[effect] || bank_lists.slots[effect]->size() < 4)
    {
        return ids;
    }
    const std::vector<uint8_t>& record = *bank_lists.slots[effect];
    const std::size_t count = xsflib::LoadLe16(record.data());
    for (std::size_t i = 0; i < count && 4 + 2 * i + 1 < record.size(); i++)
    {
        ids.push_back(xsflib::LoadLe16(&record[4 + 2 * i]));
    }
    return ids;
}

} // namespace ntdlib::dse
