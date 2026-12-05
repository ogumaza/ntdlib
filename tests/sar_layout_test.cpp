// SPDX-License-Identifier: MIT

// Tests of the cutting of sound archives into pieces and their joining (ntdlib/sar/layout.h), on archives built in each
// flavor's format: the 3DS's, the Wii U's and the Switch's. Each archive holds two sequence files, a file of other
// bytes, a sequence file laid out otherwise than the writer lays it out, and a group. The group holds a copy of a file
// that only it holds, and a copy of one of the archive's sequence files. Another archive holds a sequence file with
// bytes that no command reaches, and another one whose commands run on past a return. The commands that a program gives
// the cut make that file a sequence. A third archive's tables take new values. A fourth holds a wave sound beside a
// sequence sound, for the fields of the sounds' starts. A fifth holds sounds with some of the options and without them,
// for the places of the values. The files that stay in the bytes become runs of their own, and take new bytes: in the
// FILE block, in a group, and in both. A copy with other bytes in a group can take other new bytes than the archive's
// copy. The last archives come with group files beside them, and the cut takes those too. Another group file's copies
// all start on multiples of 64 bytes. On the 3DS and the Wii U, the cut still pads them to 32.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "xsflib/binary.h"
#include "xsflib/bytes.h"
#include "xsflib/testing/check.h"
#include "xsflib/testing/kind_of.h"

#include "layout_encodings.h"
#include "ntdlib/commands/sequence.h"
#include "ntdlib/commands/units.h"
#include "ntdlib/sar/formats.h"
#include "ntdlib/sar/groups.h"
#include "ntdlib/sar/layout.h"
#include "ntdlib/sar/refused_file.h"
#include "ntdlib/testing/layout_edits.h"
#include "ntdlib/testing/sar_files.h"
#include "ntdlib/testing/sar_tools.h"

using xsflib::testing::ErrorOf;
using xsflib::testing::KindOf;

namespace
{

using layout_encodings::CheckedFileCopies;
using layout_encodings::CheckedJoin;
using layout_encodings::CheckedReplaceFile;

namespace sar_files = ntdlib::testing::sar_files;
namespace sar_tools = ntdlib::testing::sar_tools;
using ntdlib::commands::Kind;
using ntdlib::commands::kOne;
using ntdlib::sar::Field;
using ntdlib::sar::FileCopy;
using ntdlib::sar::Flavor;
using ntdlib::sar::GroupFileLayout;
using ntdlib::sar::Layout;
using ntdlib::sar::Padding;
using ntdlib::sar::Piece;
using ntdlib::sar::RefusedFile;
using ntdlib::sar::SequencePiece;
using ntdlib::testing::layout_edits::Insert;

// A volume, a wait and an end, then a note and an end that only a sound's start reaches, at offset 5.
const std::vector<uint8_t> kSong = {0xC1, 0x64, 0x80, 0x30, 0xFF, 0x3C, 0x64, 0x30, 0xFF};
const std::vector<uint8_t> kOther = {0xC1, 0x50, 0xFF};

std::vector<uint8_t> Odd(Flavor flavor)
{
    std::vector<uint8_t> odd = sar_files::Sequence(flavor, kOther, {{"Odd", 0}});
    odd.resize(odd.size() + 32);

    return odd;
}

std::vector<uint8_t> Archive(Flavor flavor)
{
    const std::vector<uint8_t> other = sar_files::Sequence(flavor, kOther, {{"Other", 0}});
    const std::vector<uint8_t> copy = sar_files::Sequence(flavor, kOther, {{"Copy", 0}});

    sar_files::ArchiveSpec spec;
    spec.sounds = {{.name = "Song", .file = 0, .start_offset = 0},
                   {.name = "Entry", .file = 0, .start_offset = 5},
                   {.name = "Other", .file = 2},
                   {.name = "Odd", .file = 3},
                   {.name = "Copy", .file = 5}};
    spec.players = {{"PLAYER", 1}};
    spec.groups = {{"GROUP", 4}};
    spec.files = {{.bytes = sar_files::Sequence(flavor, kSong, {{"Song", 0}})},
                  {.bytes = {1, 2, 3, 4, 5}},
                  {.bytes = other},
                  {.bytes = Odd(flavor)},
                  {.bytes = sar_files::Group(flavor, {{5, copy}, {2, other}})},
                  {.group_only = true}};

    return sar_files::Archive(flavor, spec);
}

ntdlib::sar::Options OptionsFor(Flavor flavor)
{
    ntdlib::sar::Options options;
    options.flavor = flavor;

    return options;
}

Layout Cut(const std::vector<uint8_t>& archive, Flavor flavor)
{
    return ntdlib::sar::Cut(archive, OptionsFor(flavor));
}

ntdlib::sar::SoundArchive Read(const std::vector<uint8_t>& archive, Flavor flavor)
{
    return ntdlib::sar::SoundArchive::Load(archive, OptionsFor(flavor));
}

// The sequence of each sequence piece, in order.
std::vector<uint32_t> SequencesOfPieces(const Layout& layout)
{
    std::vector<uint32_t> sequences;
    for (const ntdlib::sar::Piece& piece : layout.pieces)
    {
        if (const auto* file = std::get_if<SequencePiece>(&piece))
        {
            sequences.push_back(file->sequence);
        }
    }

    return sequences;
}

std::vector<uint8_t> Join(const Layout& layout)
{
    return CheckedJoin(layout.flavor, layout.sequences, layout.pieces, layout.fields);
}

// Whether `cut` holds the commands, the copies and the fields of `layout`. The runs differ in the fields' values.
bool SameCommands(const Layout& cut, const Layout& layout)
{
    return cut.sequences == layout.sequences && SequencesOfPieces(cut) == SequencesOfPieces(layout) &&
           cut.fields == layout.fields;
}

bool Refuses(const Layout& layout)
{
    return !ErrorOf<std::invalid_argument>([&] { Join(layout); }).empty();
}

// The bytes of file `id`.
std::vector<uint8_t> FileOf(const ntdlib::sar::SoundArchive& archive, uint32_t id)
{
    const std::span<const uint8_t> data = archive.FileData(id);

    return {data.begin(), data.end()};
}

// The piece of `layout` that holds file `id` of `archive` as a run of its own, with padding after it. Nothing when no
// piece does.
std::optional<std::size_t> RunOf(const std::vector<uint8_t>& archive, Flavor flavor, const Layout& layout, uint32_t id)
{
    const ntdlib::sar::SoundArchive tables = Read(archive, flavor);
    const std::vector<std::size_t> starts = ntdlib::sar::Starts(archive, flavor, layout.pieces);
    for (std::size_t i = 0; i + 1 < layout.pieces.size(); ++i)
    {
        const auto* run = std::get_if<std::vector<uint8_t>>(&layout.pieces[i]);
        if (run && *run == FileOf(tables, id) && starts[i] == tables.FileOffset(id) &&
            std::holds_alternative<Padding>(layout.pieces[i + 1]))
        {
            return i;
        }
    }

    return std::nullopt;
}

// The pieces of `layout` in which file `id` holds `bytes`.
std::vector<Piece> Replace(const Layout& layout, uint32_t id, const std::vector<uint8_t>& bytes)
{
    return CheckedReplaceFile(layout.flavor, layout.sequences, layout.pieces, layout.fields, id, bytes);
}

// A position rounded up to a multiple of 8 bytes. Archive() starts each file 8 bytes past a multiple of 32. The cut
// then pads each file to a multiple of 8 bytes.
std::size_t Padded(std::size_t position)
{
    return (position + 7) / 8 * 8;
}

// Where the archive's file table gives the offset of file `id`.
std::size_t OffsetFieldOf(const std::vector<uint8_t>& archive, Flavor flavor, uint32_t id)
{
    const xsflib::Reader r(archive, flavor == Flavor::kCafe);
    std::size_t info = 0;
    for (uint16_t i = 0; i < r.U16(0x10); ++i)
    {
        info = r.U16(0x14 + i * 12) == 0x2001 ? r.U32(0x18 + i * 12) + 8 : info;
    }

    std::size_t table = 0;
    for (std::size_t i = 0; i < 8; ++i)
    {
        table = r.U16(info + i * 8) == 0x2106 ? info + r.U32(info + i * 8 + 4) : table;
    }

    const std::size_t entry = table + r.U32(table + 4 + id * 8 + 4);

    return entry + r.U32(entry + 4) + 4;
}

// `archive` without the zeros after file `last`. The file then ends the archive. The header's size, and the FILE
// block's size in the table of blocks and in the block's header, end where the file ends.
std::vector<uint8_t> Unpadded(const std::vector<uint8_t>& archive, Flavor flavor, uint32_t last)
{
    const ntdlib::sar::SoundArchive tables = Read(archive, flavor);
    const std::size_t end = tables.FileOffset(last).value_or(0) + tables.FileData(last).size();
    std::vector<uint8_t> unpadded(archive.begin(), archive.begin() + static_cast<std::ptrdiff_t>(end));

    const xsflib::Reader r(archive, flavor == Flavor::kCafe);
    const auto store = flavor == Flavor::kCafe ? xsflib::StoreBe32 : xsflib::StoreLe32;
    store(&unpadded[0x0C], static_cast<uint32_t>(end));
    for (uint16_t i = 0; i < r.U16(0x10); ++i)
    {
        if (r.U16(0x14 + i * 12) == 0x2002)
        {
            const uint32_t block = r.U32(0x18 + i * 12);
            store(&unpadded[0x1C + i * 12], static_cast<uint32_t>(end - block));
            store(&unpadded[block + 4], static_cast<uint32_t>(end - block));
        }
    }

    return unpadded;
}

void TestCut(Flavor flavor)
{
    const std::vector<uint8_t> archive = Archive(flavor);

    const Layout layout = Cut(archive, flavor);

    // The two sequence files and the group's copies are pieces. The copy of the second file is a piece of the same
    // sequence. The odd file stays in the bytes. Padding follows each piece: the archive's files start 8 bytes past a
    // multiple of 32.
    XSFLIB_CHECK(layout.flavor == flavor && layout.sequences.size() == 3);
    XSFLIB_CHECK((SequencesOfPieces(layout) == std::vector<uint32_t>{0, 1, 2, 1}));
    XSFLIB_CHECK(std::holds_alternative<std::vector<uint8_t>>(layout.pieces.front()));
    const auto* song = std::get_if<SequencePiece>(&layout.pieces[1]);
    XSFLIB_CHECK(song && song->version == (flavor == Flavor::kCtr ? 0x01000000u : 0x00020000u));
    XSFLIB_CHECK(std::get_if<Padding>(&layout.pieces[2]) && std::get<Padding>(layout.pieces[2]).alignment == 8);

    // The commands without the padding, in units, with the label.
    const ntdlib::commands::Sequence& commands = layout.sequences[0];
    XSFLIB_CHECK(commands.items.size() == 5 && commands.items[0].kind == Kind::kVolume);
    XSFLIB_CHECK(commands.items[3].kind == Kind::kNote && commands.items[3].velocity == 100 * kOne);
    XSFLIB_CHECK(commands.labels.size() == 1 && commands.labels[0].name == "Song" && commands.labels[0].item == 0);
    XSFLIB_CHECK(layout.sequences[1].items.size() == 2 && layout.sequences[2].labels[0].name == "Copy");

    // The two sounds that give a start count it from the first item.
    std::vector<uint32_t> starts;
    for (const Field& field : layout.fields)
    {
        if (field.to.item)
        {
            XSFLIB_CHECK(field.to.piece == 1 && field.from == (ntdlib::sar::Place{1, 0, true}));
            starts.push_back(field.to.offset);
        }
    }
    XSFLIB_CHECK((starts == std::vector<uint32_t>{0, 3}));

    XSFLIB_CHECK(Join(layout) == archive);
}

void TestEdits(Flavor flavor)
{
    const std::vector<uint8_t> archive = Archive(flavor);
    const ntdlib::sar::SoundArchive tables = Read(archive, flavor);
    const Layout layout = Cut(archive, flavor);

    // A new volume keeps the file's size.
    Layout louder = layout;
    louder.sequences[0].items[0].value.value = 120 * kOne;
    const std::vector<uint8_t> loud = Join(louder);
    XSFLIB_CHECK(loud.size() == archive.size() && loud != archive);
    XSFLIB_CHECK(Cut(loud, flavor).sequences[0].items[0].value.value == 120 * kOne);

    // A longer wait moves the second sound's start.
    Layout longer = layout;
    longer.sequences[0].items[1].value.value = 200 * kOne;
    const std::vector<uint8_t> long_wait = Join(longer);
    XSFLIB_CHECK(long_wait.size() == archive.size());
    XSFLIB_CHECK(Read(long_wait, flavor).Sounds()[1].start_offset == 6);
    XSFLIB_CHECK(Read(long_wait, flavor).Sounds()[0].start_offset == 0);
    XSFLIB_CHECK(SameCommands(Cut(long_wait, flavor), longer));

    // Twenty more waits make the file 32 bytes larger, and the files after it move.
    Layout more = layout;
    Insert(more, 0, 2, 20, 1);
    const std::vector<uint8_t> grown = Join(more);
    XSFLIB_CHECK(grown.size() == archive.size() + 32);
    const ntdlib::sar::SoundArchive grown_tables = Read(grown, flavor);
    XSFLIB_CHECK(grown_tables.GroupErrors().empty() && !grown_tables.Truncated());
    for (uint32_t id = 1; id < tables.FileCount(); ++id)
    {
        XSFLIB_CHECK(FileOf(grown_tables, id) == FileOf(tables, id));
    }
    XSFLIB_CHECK(grown_tables.Sounds()[1].start_offset == 45);
    XSFLIB_CHECK(SameCommands(Cut(grown, flavor), more));

    // Both copies of the second file grow by 64 bytes, and so does the group that holds one.
    Layout both = layout;
    Insert(both, 1, 1, 40, 0);
    const std::vector<uint8_t> copies = Join(both);
    const ntdlib::sar::SoundArchive copies_tables = Read(copies, flavor);
    XSFLIB_CHECK(copies.size() == archive.size() + 2 * 64);
    XSFLIB_CHECK(FileOf(copies_tables, 4).size() == FileOf(tables, 4).size() + 64);
    XSFLIB_CHECK(FileOf(copies_tables, 5) == FileOf(tables, 5));
    XSFLIB_CHECK(SameCommands(Cut(copies, flavor), both));
}

void TestStarts(Flavor flavor)
{
    // Twenty more waits in the first sequence move the pieces after it.
    Layout layout = Cut(Archive(flavor), flavor);
    Insert(layout, 0, 2, 20, 1);
    const std::vector<uint8_t> archive = Join(layout);
    const ntdlib::sar::SoundArchive tables = Read(archive, flavor);

    const std::vector<std::size_t> starts = ntdlib::sar::Starts(archive, flavor, layout.pieces);

    // The files of the songs, of the other sound and of the copy that only the group holds start at their sequences'
    // pieces. The odd file starts at none. Each run holds its bytes, but for the fields that Join writes.
    XSFLIB_CHECK(starts.size() == layout.pieces.size() + 1 && starts.back() == archive.size());
    const auto sequence_of = [&](uint32_t sound) -> std::optional<uint32_t>
    {
        const auto start = std::ranges::find(starts, tables.FileOffset(tables.Sounds()[sound].file_id));
        const std::size_t piece = static_cast<std::size_t>(start - starts.begin());
        const auto* file = piece < layout.pieces.size() ? std::get_if<SequencePiece>(&layout.pieces[piece]) : nullptr;

        return file ? std::optional(file->sequence) : std::nullopt;
    };
    XSFLIB_CHECK(sequence_of(0) == 0u && sequence_of(1) == 0u && sequence_of(2) == 1u && sequence_of(4) == 2u);
    XSFLIB_CHECK(!sequence_of(3));
    for (std::size_t i = 0; i < layout.pieces.size(); ++i)
    {
        const auto* run = std::get_if<std::vector<uint8_t>>(&layout.pieces[i]);
        if (!run || starts[i] + run->size() > archive.size())
        {
            XSFLIB_CHECK(!run);
            continue;
        }

        std::vector<uint8_t> laid(archive.begin() + starts[i], archive.begin() + starts[i] + run->size());
        for (const Field& field : layout.fields)
        {
            if (field.at.piece == i)
            {
                std::copy_n(run->begin() + field.at.offset, 4, laid.begin() + field.at.offset);
            }
        }
        XSFLIB_CHECK(laid == *run);
    }

    // Pieces that run past the archive's end.
    XSFLIB_CHECK(!ErrorOf<std::invalid_argument>(
                      [&] { ntdlib::sar::Starts(std::span(archive).first(archive.size() - 1), flavor, layout.pieces); })
                      .empty());
}

// The fields of the sounds' starts. Song starts at 0 and Entry at 5, each with the option. The other sounds' entries
// leave the start out. Cut makes both fields fields of the layout. A wave sound has no start. StartFields refuses an
// archive read in the other byte order.
void TestStartFields(Flavor flavor)
{
    const std::vector<uint8_t> archive = Archive(flavor);
    const Layout layout = Cut(archive, flavor);
    const std::vector<std::size_t> starts = ntdlib::sar::Starts(archive, flavor, layout.pieces);
    sar_files::ArchiveSpec spec;
    spec.sounds = {{.name = "Wave", .kind = sar_files::SoundSpec::kWaveSound, .file = 1},
                   {.name = "Song", .file = 0, .start_offset = 5}};
    spec.players = {{"PLAYER", 1}};
    spec.files = {{.bytes = sar_files::Sequence(flavor, kSong, {{"Song", 0}})}, {.bytes = {1, 2, 3, 4}}};
    const std::vector<uint8_t> waves = sar_files::Archive(flavor, spec);
    const Flavor other = flavor == Flavor::kCafe ? Flavor::kNx : Flavor::kCafe;

    const std::vector<std::optional<std::size_t>> fields = ntdlib::sar::StartFields(archive, flavor);
    const std::vector<std::optional<std::size_t>> wave_fields = ntdlib::sar::StartFields(waves, flavor);
    const bool refused = !ErrorOf<xsflib::FormatError>([&] { ntdlib::sar::StartFields(archive, other); }).empty();

    // A missing position reads the archive's first bytes, and its check fails.
    const bool big_endian = flavor == Flavor::kCafe;
    const xsflib::Reader r(archive, big_endian);
    const auto in_layout = [&](const std::optional<std::size_t>& at)
    {
        const auto lies_at = [&](const Field& field)
        {
            return field.to.item && at && starts[field.at.piece] + field.at.offset == *at;
        };

        return std::ranges::any_of(layout.fields, lies_at);
    };
    XSFLIB_CHECK(fields.size() == 5 && fields[0] && fields[1] && !fields[2] && !fields[3] && !fields[4]);
    XSFLIB_CHECK(r.U32(fields[0].value_or(0)) == 0 && r.U32(fields[1].value_or(0)) == 5);
    XSFLIB_CHECK(in_layout(fields[0]) && in_layout(fields[1]));
    XSFLIB_CHECK(wave_fields.size() == 2 && !wave_fields[0] && wave_fields[1]);
    XSFLIB_CHECK(xsflib::Reader(waves, big_endian).U32(wave_fields[1].value_or(0)) == 5);
    XSFLIB_CHECK(refused);
}

void TestRefusals(Flavor flavor)
{
    const Layout layout = Cut(Archive(flavor), flavor);

    // A piece that names a sequence missing from the layout.
    Layout missing = layout;
    missing.sequences.pop_back();
    XSFLIB_CHECK(Refuses(missing));

    // A sound's start past its sequence.
    Layout past = layout;
    for (Field& field : past.fields)
    {
        field.to.offset = field.to.item ? 100 : field.to.offset;
    }
    XSFLIB_CHECK(Refuses(past));

    // A field in a sequence piece, and a distance below zero.
    Layout in_piece = layout;
    in_piece.fields[0].at = {1, 0, false};
    XSFLIB_CHECK(Refuses(in_piece));
    Layout backwards = layout;
    std::swap(backwards.fields[0].from, backwards.fields[0].to);
    XSFLIB_CHECK(Refuses(backwards));
}

void TestBytes(Flavor flavor)
{
    // A file whose location points inside the first sequence file keeps that file in the bytes.
    std::vector<uint8_t> inside = Archive(flavor);
    const xsflib::Reader r(inside, flavor == Flavor::kCafe);
    const uint32_t offset = r.U32(OffsetFieldOf(inside, flavor, 0)) + 0x10;
    uint8_t* field = &inside[OffsetFieldOf(inside, flavor, 1)];
    flavor == Flavor::kCafe ? xsflib::StoreBe32(field, offset) : xsflib::StoreLe32(field, offset);

    const Layout kept = Cut(inside, flavor);

    XSFLIB_CHECK(kept.sequences.size() == 2 && kept.sequences[0].labels[0].name == "Other");
    XSFLIB_CHECK(Join(kept) == inside);

    // In an archive cut short, the fields that point past the end count from there. The archive stays as short of its
    // size after a sequence grows.
    std::vector<uint8_t> short_archive = Archive(flavor);
    short_archive.resize(short_archive.size() - 8);

    Layout cut = Cut(short_archive, flavor);

    XSFLIB_CHECK(cut.sequences.size() == 3 && Join(cut) == short_archive);
    Insert(cut, 0, 2, 20, 1);
    const std::vector<uint8_t> grown = Join(cut);
    const xsflib::Reader header(grown, flavor == Flavor::kCafe);
    XSFLIB_CHECK(grown.size() == short_archive.size() + 32 && header.U32(0x0C) == grown.size() + 8);

    // A group that is partly past the end stays whole in the bytes, with the file that only it holds.
    std::vector<uint8_t> shorter = Archive(flavor);
    shorter.resize(shorter.size() - 0x30);

    const Layout without_group = Cut(shorter, flavor);

    XSFLIB_CHECK(without_group.sequences.size() == 2 && Join(without_group) == shorter);
    XSFLIB_CHECK((SequencesOfPieces(without_group) == std::vector<uint32_t>{0, 1}));

    // A file with bytes that no command reaches stays in the bytes. After its end, a jump leads into the middle of its
    // volume. Only the Switch's commands take their arguments little-endian.
    std::vector<uint8_t> stray = {0xC1, 0x64, 0xFF, 0x89, 0x01, 0x00, 0x00, 0xFF};
    if (flavor != Flavor::kNx)
    {
        std::swap(stray[4], stray[6]);
    }
    sar_files::ArchiveSpec spec;
    spec.sounds = {{.name = "Stray", .file = 0}, {.name = "Other", .file = 1}};
    spec.players = {{"PLAYER", 1}};
    spec.files = {{.bytes = sar_files::Sequence(flavor, stray, {{"Stray", 0}})},
                  {.bytes = sar_files::Sequence(flavor, kOther, {{"Other", 0}})}};
    const std::vector<uint8_t> strays = sar_files::Archive(flavor, spec);

    const Layout stays = Cut(strays, flavor);

    XSFLIB_CHECK(stays.sequences.size() == 1 && stays.sequences[0].labels[0].name == "Other");
    XSFLIB_CHECK(Join(stays) == strays);
}

// A sequence file whose commands run on past a return outside every call stays in the bytes: no label or start leads
// to the commands after the return, and the decoder can't guess them. They jump past an end to commands that nothing
// else leads to. Commands that a program gives the cut take the decoder's place where they give the file's bytes back,
// and the file becomes a sequence with them. Commands that don't give a file's bytes back leave it as the decoder cuts
// it.
void TestKnown(Flavor flavor)
{
    std::vector<uint8_t> run_on = {0xC1, 0x64, 0xFD, 0x89, 0x08, 0x00, 0x00, 0xFF, 0xC1, 0x20, 0xFF};
    if (flavor != Flavor::kNx)
    {
        std::swap(run_on[4], run_on[6]);
    }
    const auto archive_of = [flavor, &run_on](const std::vector<std::pair<std::string, uint32_t>>& labels)
    {
        sar_files::ArchiveSpec spec;
        spec.sounds = {{.name = "RunOn", .file = 0}, {.name = "Other", .file = 1}};
        spec.players = {{"PLAYER", 1}};
        spec.files = {{.bytes = sar_files::Sequence(flavor, run_on, labels)},
                      {.bytes = sar_files::Sequence(flavor, kOther, {{"Other", 0}})}};
        return sar_files::Archive(flavor, spec);
    };
    const std::vector<uint8_t> archive = archive_of({{"RunOn", 0}});
    const Layout stays = Cut(archive, flavor);
    XSFLIB_CHECK(stays.sequences.size() == 1 && stays.sequences[0].labels[0].name == "Other");

    // A label after the return leads the decoder there. Without the label, its commands are the file's.
    const Layout labelled = Cut(archive_of({{"RunOn", 0}, {"After", 3}}), flavor);
    XSFLIB_CHECK(labelled.sequences.size() == 2);
    if (labelled.sequences.size() != 2 || stays.sequences.size() != 1)
    {
        return;
    }
    ntdlib::commands::Sequence commands = labelled.sequences[0];
    XSFLIB_CHECK(commands.items.size() == 6 && commands.labels.size() == 2 && commands.labels[1].name == "After");
    commands.labels.pop_back();

    const Layout given = ntdlib::sar::Cut(archive, {}, OptionsFor(flavor), {{0, commands}, {1, commands}});
    XSFLIB_CHECK(given.sequences.size() == 2);
    if (given.sequences.size() == 2)
    {
        XSFLIB_CHECK(given.sequences[0] == commands && given.sequences[1] == stays.sequences[0]);
    }
    XSFLIB_CHECK((SequencesOfPieces(given) == std::vector<uint32_t>{0, 1}));
    XSFLIB_CHECK(Join(given) == archive);
}

// The tables' values change where the reader reads them. Sound "Song" holds every option, with bytes beside the values
// and a release priority fix of 2. Sound "Plain" holds none and lists no banks: its options and banks stay as the
// reader gives them. Writing the first values back gives the archive back.
void TestTableValues(Flavor flavor)
{
    sar_files::ArchiveSpec spec;
    spec.sounds = {{.name = "Song",
                    .file = 0,
                    .volume = 100,
                    .pan = 0x5A5A0001,
                    .priority = 0x3C3C0040,
                    .banks = {0, 0xFFFFFFFF},
                    .start_offset = 0,
                    .channel_priority = 0xAB000240},
                   {.name = "Plain", .file = 0, .player = 1}};
    spec.banks = {{"BANK_A", 1}, {"BANK_B", 1}};
    spec.players = {{"PLAYER", 1}, {"OTHER", 2}};
    spec.files = {{.bytes = sar_files::Sequence(flavor, kSong, {{"Song", 0}})}, {.bytes = {1, 2, 3, 4}}};
    const std::vector<uint8_t> archive = sar_files::Archive(flavor, spec);
    ntdlib::sar::Options strict = OptionsFor(flavor);
    strict.rules = ntdlib::sar::Rules::kStopAtFirstProblem;
    const ntdlib::sar::SoundArchive before = ntdlib::sar::SoundArchive::Load(archive, strict);
    std::vector<ntdlib::sar::SoundInfo> sounds = before.Sounds();
    std::vector<ntdlib::sar::PlayerInfo> players = before.Players();
    ntdlib::sar::SoundInfo& song = sounds[0];
    song.player_id = 0x04000001;
    song.volume = 90;
    song.pan_mode = 1;
    song.pan_curve = 2;
    song.player_priority = 70;
    song.actor_player_id = 1;
    song.banks[0] = 0x03000001;
    song.allocate_track_flags = 3;
    song.channel_priority = 80;
    ntdlib::sar::SoundInfo& plain = sounds[1];
    plain.volume = 50;
    plain.player_priority = 99;
    plain.channel_priority = 1;
    plain.banks = {0x03000000};
    players[1].playable_sound_max = 7;

    std::vector<uint8_t> written = archive;
    ntdlib::sar::WriteTableValues(written, flavor, before.Sounds(), before.Players());
    const bool unchanged = written == archive;
    ntdlib::sar::WriteTableValues(written, flavor, sounds, players);
    const ntdlib::sar::SoundArchive after = ntdlib::sar::SoundArchive::Load(written, strict);
    std::vector<uint8_t> restored = written;
    ntdlib::sar::WriteTableValues(restored, flavor, before.Sounds(), before.Players());

    const ntdlib::sar::SoundInfo& s = after.Sounds()[0];
    const ntdlib::sar::SoundInfo& p = after.Sounds()[1];
    XSFLIB_CHECK(unchanged && written != archive && restored == archive);
    XSFLIB_CHECK(s.volume == 90 && s.pan_mode == 1 && s.pan_curve == 2 && s.allocate_track_flags == 3);
    XSFLIB_CHECK((s.banks == std::vector<uint32_t>{0x03000001, 0xFFFFFFFF}));
    XSFLIB_CHECK(s.channel_priority == 80 && s.release_priority_fix && s.start_offset == 0);
    XSFLIB_CHECK(s.player_id == 0x04000001u && s.player_priority == 70 && s.actor_player_id == 1);
    XSFLIB_CHECK(p.volume == 50 && p.player_priority == 64 && p.channel_priority == 64 && p.banks.empty());
    XSFLIB_CHECK(after.Players().size() == 2u && after.Players()[1].playable_sound_max == 7);

    // A release priority fix turned off writes 0 into its byte. The byte above it keeps its value.
    song.release_priority_fix = false;
    std::vector<uint8_t> off = archive;
    ntdlib::sar::WriteTableValues(off, flavor, sounds, players);
    const std::vector<uint8_t> channel = flavor == Flavor::kCafe ? std::vector<uint8_t>{0xAB, 0x00, 0x00, 0x50}
                                                                 : std::vector<uint8_t>{0x50, 0x00, 0x00, 0xAB};

    XSFLIB_CHECK(!ntdlib::sar::SoundArchive::Load(off, strict).Sounds()[0].release_priority_fix);
    XSFLIB_CHECK(std::search(off.begin(), off.end(), channel.begin(), channel.end()) != off.end());
}

// The places of the optional values. Song holds every option, Plain none, Wave a pan and Ranked a priority. A new
// value reads back where TableValuePlaces finds a place for it, and nowhere else. Ranked plays file 2. Its entry
// follows Wave's details, and its first word has bit 1 set: a reader that took Wave for a sequence sound would find a
// channel priority there. The header and the INFO block give the places by themselves. An archive read in the other
// byte order, or cut short inside its INFO block, is refused.
void TestValuePlaces(Flavor flavor)
{
    using ntdlib::sar::ValuePlaces;
    sar_files::ArchiveSpec spec;
    spec.sounds = {
        {.name = "Song", .file = 0, .pan = 0x0001, .priority = 0x0140, .banks = {0}, .channel_priority = 0x40},
        {.name = "Plain", .file = 0},
        {.name = "Wave", .kind = sar_files::SoundSpec::kWaveSound, .file = 1, .pan = 0x0100},
        {.name = "Ranked", .file = 2, .priority = 0x0040}};
    spec.banks = {{"BANK", 1}};
    spec.players = {{"PLAYER", 1}};
    spec.files = {{.bytes = sar_files::Sequence(flavor, kSong, {{"Song", 0}})},
                  {.bytes = {1, 2, 3, 4}},
                  {.bytes = sar_files::Sequence(flavor, kOther, {{"Ranked", 0}})}};
    const std::vector<uint8_t> archive = sar_files::Archive(flavor, spec);
    ntdlib::sar::Options strict = OptionsFor(flavor);
    strict.rules = ntdlib::sar::Rules::kStopAtFirstProblem;
    const ntdlib::sar::SoundArchive before = ntdlib::sar::SoundArchive::Load(archive, strict);
    std::vector<ntdlib::sar::SoundInfo> sounds = before.Sounds();
    for (ntdlib::sar::SoundInfo& sound : sounds)
    {
        sound.pan_curve = 5;
        sound.player_priority = 33;
        sound.channel_priority = 99;
    }
    std::vector<uint8_t> written = archive;
    ntdlib::sar::WriteTableValues(written, flavor, sounds, before.Players());
    const std::vector<ntdlib::sar::SoundInfo> after = ntdlib::sar::SoundArchive::Load(written, strict).Sounds();

    // The INFO block ends the bytes that the reader reads.
    const std::string_view kMagic = "INFO";
    const auto info = static_cast<std::size_t>(
        std::search(archive.begin(), archive.end(), kMagic.begin(), kMagic.end()) - archive.begin());
    const std::size_t end = info + xsflib::Reader(archive, flavor == Flavor::kCafe).U32(info + 4);
    const Flavor other = flavor == Flavor::kCafe ? Flavor::kNx : Flavor::kCafe;
    const auto refused = [](std::span<const uint8_t> bytes, Flavor read_as)
    {
        return !ErrorOf<xsflib::FormatError>([&] { ntdlib::sar::TableValuePlaces(bytes, read_as); }).empty();
    };

    const std::vector<ValuePlaces> places = ntdlib::sar::TableValuePlaces(archive, flavor);
    const std::vector<ValuePlaces> head = ntdlib::sar::TableValuePlaces(std::span(archive).first(end), flavor);

    const std::vector<ValuePlaces> expected = {
        {true, true, true}, {false, false, false}, {true, false, false}, {false, true, false}};
    XSFLIB_CHECK(places == expected && head == places && after.size() == places.size());
    for (std::size_t i = 0; i < places.size() && i < after.size(); ++i)
    {
        const ntdlib::sar::SoundInfo& sound = after[i];
        const ValuePlaces changed{sound.pan_curve == 5, sound.player_priority == 33, sound.channel_priority == 99};
        XSFLIB_CHECK(changed == places[i]);
    }
    XSFLIB_CHECK(refused(archive, other) && refused(std::span(archive).first(info + 16), flavor));
}

// The file of other bytes and the odd sequence file become runs of their own. The group holds fields, and stays in the
// bytes. A longer file of other bytes moves the files after it, and the tables follow. A shorter odd file moves them
// back. A new cut of the new archive gives the same fields. In an archive cut short, the group is partly past the
// end, and a longer file still goes in. Without the fields, a shorter odd file leaves the group past the end.
void TestFiles(Flavor flavor)
{
    const std::vector<uint8_t> archive = Archive(flavor);
    const ntdlib::sar::SoundArchive tables = Read(archive, flavor);
    const Layout layout = Cut(archive, flavor);
    const std::vector<uint8_t> kLonger(40, 0x5A);
    const std::vector<uint8_t> kShorter = {7, 7, 7};
    std::vector<uint8_t> short_archive = archive;
    short_archive.resize(short_archive.size() - 0x30);
    const Layout short_layout = Cut(short_archive, flavor);

    const std::vector<uint8_t> grown =
        CheckedJoin(flavor, layout.sequences, Replace(layout, 1, kLonger), layout.fields);
    const std::vector<uint8_t> shrunk =
        CheckedJoin(flavor, layout.sequences, Replace(layout, 3, kShorter), layout.fields);
    const std::vector<uint8_t> short_grown =
        CheckedJoin(flavor, short_layout.sequences, Replace(short_layout, 1, kLonger), short_layout.fields);
    Layout unfollowed = layout;
    unfollowed.fields.clear();
    const std::string lost = ErrorOf<std::invalid_argument>([&] { Replace(unfollowed, 3, kShorter); });

    XSFLIB_CHECK(RunOf(archive, flavor, layout, 1) && RunOf(archive, flavor, layout, 3));
    XSFLIB_CHECK(!RunOf(archive, flavor, layout, 4));
    const ntdlib::sar::SoundArchive grown_tables = Read(grown, flavor);
    XSFLIB_CHECK(grown.size() == archive.size() + Padded(40) - Padded(5) && FileOf(grown_tables, 1) == kLonger);
    XSFLIB_CHECK(grown_tables.GroupErrors().empty() && !grown_tables.Truncated());
    const ntdlib::sar::SoundArchive shrunk_tables = Read(shrunk, flavor);
    const std::size_t odd = FileOf(tables, 3).size();
    XSFLIB_CHECK(shrunk.size() == archive.size() - Padded(odd) + Padded(3) && FileOf(shrunk_tables, 3) == kShorter);
    for (const uint32_t id : {0u, 2u, 4u, 5u})
    {
        XSFLIB_CHECK(FileOf(grown_tables, id) == FileOf(tables, id) && FileOf(shrunk_tables, id) == FileOf(tables, id));
    }
    XSFLIB_CHECK(FileOf(grown_tables, 3) == FileOf(tables, 3) && FileOf(shrunk_tables, 1) == FileOf(tables, 1));
    const Layout recut = Cut(grown, flavor);
    XSFLIB_CHECK(recut.fields == layout.fields && RunOf(grown, flavor, recut, 1));
    XSFLIB_CHECK(short_grown.size() == short_archive.size() + Padded(40) - Padded(5));
    XSFLIB_CHECK(FileOf(Read(short_grown, flavor), 1) == kLonger);

    // Without the fields, the group's offset points where the shorter archive holds only part of it. The tables no
    // longer list the files in the group.
    XSFLIB_CHECK(lost == "the archive's tables don't follow the new bytes of file 3");
}

// A group holds a copy of a file of other bytes, and a file that only it holds. A longer file goes into both copies of
// the first, and the group grows. A longer file that only the group holds makes it grow too. The group itself isn't a
// run of its own.
void TestFilesInGroups(Flavor flavor)
{
    const std::vector<uint8_t> kFirst = {1, 2, 3, 4, 5};
    const std::vector<uint8_t> kOnly = {6, 7, 8};
    sar_files::ArchiveSpec spec;
    spec.sounds = {{.name = "Song", .file = 0}};
    spec.players = {{"PLAYER", 1}};
    spec.groups = {{"GROUP", 2}};
    spec.files = {{.bytes = sar_files::Sequence(flavor, kSong, {{"Song", 0}})},
                  {.bytes = kFirst},
                  {.bytes = sar_files::Group(flavor, {{1, kFirst}, {3, kOnly}})},
                  {.group_only = true}};
    const std::vector<uint8_t> archive = sar_files::Archive(flavor, spec);
    const ntdlib::sar::SoundArchive tables = Read(archive, flavor);
    const Layout layout = Cut(archive, flavor);
    const std::vector<uint8_t> kLonger(20, 0x5A);
    const std::vector<uint8_t> kLongest(50, 0xA5);

    const ntdlib::sar::SoundArchive both =
        Read(CheckedJoin(flavor, layout.sequences, Replace(layout, 1, kLonger), layout.fields), flavor);
    const ntdlib::sar::SoundArchive grouped =
        Read(CheckedJoin(flavor, layout.sequences, Replace(layout, 3, kLongest), layout.fields), flavor);
    const std::string refusal = ErrorOf<std::invalid_argument>([&] { Replace(layout, 2, kLonger); });

    const std::vector<uint8_t> group = FileOf(both, 2);
    XSFLIB_CHECK(FileOf(both, 1) == kLonger && FileOf(both, 3) == kOnly && FileOf(both, 0) == FileOf(tables, 0));
    XSFLIB_CHECK(group.size() == FileOf(tables, 2).size() + Padded(20) - Padded(5));
    XSFLIB_CHECK(std::ranges::search(group, kLonger).begin() != group.end());
    XSFLIB_CHECK(both.GroupErrors().empty() && grouped.GroupErrors().empty());
    XSFLIB_CHECK(FileOf(grouped, 3) == kLongest && FileOf(grouped, 1) == kFirst);
    XSFLIB_CHECK(FileOf(grouped, 2).size() == FileOf(tables, 2).size() + Padded(50) - Padded(3));
    XSFLIB_CHECK(refusal == "a copy of file 2 isn't a piece of its own");
}

// A group holds a copy of a file with other bytes, and a file that only it holds. FileCopies gives both copies of the
// first, in the order of their starts, and the one copy of the second. A file missing from the archive has none.
void TestFileCopies(Flavor flavor)
{
    const std::vector<uint8_t> kFirst = {1, 2, 3, 4, 5};
    const std::vector<uint8_t> kOtherBytes = {9, 8, 7, 6, 5};
    const std::vector<uint8_t> kOnly = {6, 7, 8};
    sar_files::ArchiveSpec spec;
    spec.sounds = {{.name = "Song", .file = 0}};
    spec.players = {{"PLAYER", 1}};
    spec.groups = {{"GROUP", 2}};
    spec.files = {{.bytes = sar_files::Sequence(flavor, kSong, {{"Song", 0}})},
                  {.bytes = kFirst},
                  {.bytes = sar_files::Group(flavor, {{1, kOtherBytes}, {3, kOnly}})},
                  {.group_only = true}};
    const std::vector<uint8_t> archive = sar_files::Archive(flavor, spec);
    const ntdlib::sar::SoundArchive tables = Read(archive, flavor);
    const Layout layout = Cut(archive, flavor);
    const auto copies_of = [&](uint32_t file)
    {
        return CheckedFileCopies(flavor, layout.sequences, layout.pieces, layout.fields, file);
    };

    const std::vector<FileCopy> copies = copies_of(1);
    const std::vector<FileCopy> only_copies = copies_of(3);

    XSFLIB_CHECK(copies.size() == 2 && only_copies.size() == 1 && copies_of(7).empty());
    if (copies.size() == 2 && only_copies.size() == 1)
    {
        XSFLIB_CHECK(copies[0].start == tables.FileOffset(1) && !copies[0].group && copies[0].bytes == kFirst);
        XSFLIB_CHECK(copies[1].start > copies[0].start && copies[1].group == 2u && copies[1].bytes == kOtherBytes);
        XSFLIB_CHECK(only_copies[0].group == 2u && only_copies[0].bytes == kOnly);
    }
}

// A group holds a copy of a file with other bytes. With the bytes of each copy, ReplaceFile gives each copy the bytes
// that the call gives it, and the call sees the copies as FileCopies gives them. The group's file grows by the
// group's copy.
void TestCopyBytes(Flavor flavor)
{
    const std::vector<uint8_t> kFirst = {1, 2, 3, 4, 5};
    const std::vector<uint8_t> kOtherBytes = {9, 8, 7, 6, 5};
    sar_files::ArchiveSpec spec;
    spec.sounds = {{.name = "Song", .file = 0}};
    spec.players = {{"PLAYER", 1}};
    spec.groups = {{"GROUP", 2}};
    spec.files = {{.bytes = sar_files::Sequence(flavor, kSong, {{"Song", 0}})},
                  {.bytes = kFirst},
                  {.bytes = sar_files::Group(flavor, {{1, kOtherBytes}})}};
    const std::vector<uint8_t> archive = sar_files::Archive(flavor, spec);
    const ntdlib::sar::SoundArchive tables = Read(archive, flavor);
    const Layout layout = Cut(archive, flavor);
    const std::vector<uint8_t> kLonger(20, 0x5A);
    const std::vector<uint8_t> kGroupLonger(30, 0xA5);

    std::vector<FileCopy> seen;
    const ntdlib::sar::ReplacedPieces pieces =
        ntdlib::sar::ReplaceFile(flavor, layout.sequences, layout.pieces, layout.fields, {}, 1,
                                 [&](const FileCopy& copy)
                                 {
                                     seen.push_back(copy);
                                     return copy.group ? kGroupLonger : kLonger;
                                 });
    std::ranges::sort(seen, {}, &FileCopy::start);
    const std::vector<FileCopy> copies = CheckedFileCopies(flavor, layout.sequences, pieces.pieces, layout.fields, 1);
    const ntdlib::sar::SoundArchive read =
        Read(CheckedJoin(flavor, layout.sequences, pieces.pieces, layout.fields), flavor);

    XSFLIB_CHECK(seen == CheckedFileCopies(flavor, layout.sequences, layout.pieces, layout.fields, 1));
    XSFLIB_CHECK(copies.size() == 2 && FileOf(read, 1) == kLonger && read.GroupErrors().empty());
    if (copies.size() == 2)
    {
        XSFLIB_CHECK(copies[0].bytes == kLonger && !copies[0].group);
        XSFLIB_CHECK(copies[1].bytes == kGroupLonger && copies[1].group == 2u);
    }
    XSFLIB_CHECK(FileOf(read, 2).size() == FileOf(tables, 2).size() + Padded(30) - Padded(5));
    XSFLIB_CHECK(FileOf(read, 0) == FileOf(tables, 0));
}

// ReplaceFile refuses a file missing from the archive, an empty file, a file in a layout that keeps it inside a run, a
// file whose bytes another file ID names too, and fields that don't follow the new size.
void TestFileRefusals(Flavor flavor)
{
    sar_files::ArchiveSpec spec;
    spec.sounds = {{.name = "Song", .file = 0}};
    spec.players = {{"PLAYER", 1}};
    spec.files = {{.bytes = sar_files::Sequence(flavor, kSong, {{"Song", 0}})},
                  {.bytes = {1, 2, 3, 4, 5}},
                  {.bytes = {6, 7}},
                  {.bytes = {}}};
    const std::vector<uint8_t> archive = sar_files::Archive(flavor, spec);
    const Layout layout = Cut(archive, flavor);
    Layout one_run;
    one_run.flavor = flavor;
    one_run.pieces = {archive};
    Layout unfollowed = layout;
    unfollowed.fields.clear();

    // A run that holds file 1 and the bytes after it. A cut keeps a file that way when the file can't become a run of
    // its own.
    Layout inside = layout;
    const std::size_t first = RunOf(archive, flavor, layout, 1).value_or(0);
    auto& run = std::get<std::vector<uint8_t>>(inside.pieces[first]);
    run.resize(Padded(run.size()));
    const auto& next = std::get<std::vector<uint8_t>>(inside.pieces[first + 2]);
    run.insert(run.end(), next.begin(), next.end());
    inside.pieces.erase(inside.pieces.begin() + static_cast<std::ptrdiff_t>(first) + 1,
                        inside.pieces.begin() + static_cast<std::ptrdiff_t>(first) + 3);
    inside.fields.clear();

    // Only the fields that count from the start of file 1: its size follows, and the offset of file 2 doesn't.
    Layout sized = layout;
    std::erase_if(sized.fields, [&](const Field& field) { return field.from.piece != first; });

    // File 2 names the bytes of file 1 too: the offset and the size that follow it in the file table.
    std::vector<uint8_t> shared = archive;
    std::copy_n(archive.begin() + OffsetFieldOf(archive, flavor, 1), 8,
                shared.begin() + OffsetFieldOf(archive, flavor, 2));
    const Layout shared_layout = Cut(shared, flavor);
    const std::vector<uint8_t> kLonger(40, 0x5A);

    const auto refusal = [&](const Layout& cut, uint32_t id)
    {
        return ErrorOf<std::invalid_argument>([&] { Replace(cut, id, kLonger); });
    };

    XSFLIB_CHECK(refusal(layout, 4) == "the archive holds no file 4");
    XSFLIB_CHECK(refusal(layout, 3) == "a copy of file 3 isn't a piece of its own");
    XSFLIB_CHECK(refusal(one_run, 1) == "a copy of file 1 isn't a piece of its own");
    XSFLIB_CHECK(refusal(shared_layout, 1) == "file 1 shares its bytes with file 2");
    XSFLIB_CHECK(refusal(unfollowed, 1) == "the archive's tables don't follow the new bytes of file 1");
    XSFLIB_CHECK(refusal(unfollowed, 2) == "the archive's tables don't follow the new bytes of file 2");
    XSFLIB_CHECK(refusal(inside, 1) == "a copy of file 1 isn't a piece of its own");
    XSFLIB_CHECK(refusal(sized, 1) == "the archive's tables don't follow the new bytes of file 1");

    const auto why = [&](const Layout& cut, uint32_t id)
    {
        return KindOf<RefusedFile>([&] { Replace(cut, id, kLonger); });
    };
    XSFLIB_CHECK(why(layout, 4) == ntdlib::sar::FileRefusal::kNoFile);
    XSFLIB_CHECK(why(layout, 3) == ntdlib::sar::FileRefusal::kNotAPiece);
    XSFLIB_CHECK(why(shared_layout, 1) == ntdlib::sar::FileRefusal::kSharedBytes);
    XSFLIB_CHECK(refusal(layout, 1).empty());
}

// A file that ends the archive, with no zeros after it, becomes a piece with padding to 1 byte after it: a file of
// other bytes, or a sequence file. The pieces join to give the archive back. A longer or shorter file, or a sequence
// with more commands, gives the archive that the builder makes with it, without the zeros after it.
void TestLastFiles(Flavor flavor)
{
    // A sequence file and a file of other bytes, in either order.
    const auto archive = [&](const std::vector<uint8_t>& other, const std::vector<uint8_t>& song, bool song_last)
    {
        sar_files::ArchiveSpec spec;
        spec.sounds = {{.name = "Song", .file = song_last ? 1u : 0u}};
        spec.players = {{"PLAYER", 1}};
        spec.files = {{.bytes = sar_files::Sequence(flavor, song, {{"Song", 0}})}, {.bytes = other}};
        if (song_last)
        {
            std::swap(spec.files[0], spec.files[1]);
        }

        return Unpadded(sar_files::Archive(flavor, spec), flavor, 1);
    };
    const std::vector<uint8_t> kOtherFile = {1, 2, 3, 4, 5};
    const std::vector<uint8_t> kLonger(40, 0x5A);
    const std::vector<uint8_t> kShorter = {7, 7, 7};
    std::vector<uint8_t> longer_song;
    for (int i = 0; i < 21; ++i)
    {
        longer_song.insert(longer_song.end(), {0xC1, 0x50});
    }
    longer_song.push_back(0xFF);
    const std::vector<uint8_t> other_last = archive(kOtherFile, kOther, false);
    const std::vector<uint8_t> song_last = archive(kOtherFile, kOther, true);
    const Layout layout = Cut(other_last, flavor);
    Layout song_layout = Cut(song_last, flavor);

    const std::vector<uint8_t> grown =
        CheckedJoin(flavor, layout.sequences, Replace(layout, 1, kLonger), layout.fields);
    const std::vector<uint8_t> shrunk =
        CheckedJoin(flavor, layout.sequences, Replace(layout, 1, kShorter), layout.fields);
    const std::vector<uint8_t> song_joined = Join(song_layout);
    Insert(song_layout, 0, 1, 20, 0);
    const std::vector<uint8_t> song_grown = Join(song_layout);

    XSFLIB_CHECK(Join(layout) == other_last && RunOf(other_last, flavor, layout, 1));
    XSFLIB_CHECK(layout.pieces.back() == Piece{Padding{1}});
    XSFLIB_CHECK(grown == archive(kLonger, kOther, false) && shrunk == archive(kShorter, kOther, false));
    XSFLIB_CHECK(song_joined == song_last && (SequencesOfPieces(song_layout) == std::vector<uint32_t>{0}));
    XSFLIB_CHECK(song_layout.pieces.back() == Piece{Padding{1}});
    XSFLIB_CHECK(song_grown == archive(kOtherFile, longer_song, true));
}

// The sequence of each sequence piece of `pieces`, in order.
std::vector<uint32_t> SequencesOf(std::span<const Piece> pieces)
{
    std::vector<uint32_t> sequences;
    for (const Piece& piece : pieces)
    {
        if (const auto* file = std::get_if<SequencePiece>(&piece))
        {
            sequences.push_back(file->sequence);
        }
    }

    return sequences;
}

// An archive with a group that the game keeps beside it, and the group's file. The group's file holds copies of the
// archive's sequence file and of a file of other bytes, and a file and a sequence file that only it holds.
struct Beside
{
    std::vector<uint8_t> archive;
    std::vector<std::vector<uint8_t>> group_files;
};

Beside ArchiveBeside(Flavor flavor, const std::vector<uint8_t>& copy)
{
    const std::vector<uint8_t> song = sar_files::Sequence(flavor, kSong, {{"Song", 0}});
    const std::vector<uint8_t> only_song = sar_files::Sequence(flavor, kOther, {{"Only", 0}});
    sar_files::ArchiveSpec spec;
    spec.sounds = {{.name = "Song", .file = 0, .start_offset = 5}, {.name = "Only", .file = 3}};
    spec.players = {{"PLAYER", 1}};
    spec.groups = {{"GROUP", ntdlib::sar::kExternalGroupFile}};
    spec.files = {{.bytes = song}, {.bytes = {1, 2, 3, 4, 5}}, {.group_only = true}, {.group_only = true}};

    return {sar_files::Archive(flavor, spec),
            {sar_files::Group(flavor, {{0, copy}, {1, {1, 2, 3, 4, 5}}, {2, {6, 7, 8}}, {3, only_song}})}};
}

// The bytes of `layout`'s group files, joined.
std::vector<std::vector<uint8_t>> JoinGroupFiles(const Layout& layout)
{
    std::vector<std::vector<uint8_t>> joined;
    for (const GroupFileLayout& group_file : layout.group_files)
    {
        joined.push_back(CheckedJoin(layout.flavor, layout.sequences, group_file.pieces, group_file.fields));
    }

    return joined;
}

// The archive that `layout` joins to, read with its group files.
ntdlib::sar::SoundArchive ReadWithGroupFiles(const Layout& layout)
{
    ntdlib::sar::SoundArchive archive = Read(Join(layout), layout.flavor);
    for (const std::vector<uint8_t>& group_file : JoinGroupFiles(layout))
    {
        archive.AddGroupFile(group_file);
    }

    return archive;
}

// The cut takes the group's file beside the archive. Its copy of the archive's sequence file becomes a piece of the
// archive's sequence, and its other files runs of their own. The sequence file that only the group's file holds becomes
// a sequence after the archive's. The archive's pieces and fields stay as Cut makes them without the group's file: no
// sound's entry holds a start inside that file. Each joins to give its bytes back.
void TestGroupFiles(Flavor flavor)
{
    const Beside beside = ArchiveBeside(flavor, sar_files::Sequence(flavor, kSong, {{"Song", 0}}));
    const Layout layout = ntdlib::sar::Cut(beside.archive, beside.group_files, OptionsFor(flavor));
    const Layout alone = Cut(beside.archive, flavor);

    XSFLIB_CHECK(layout.pieces == alone.pieces && layout.fields == alone.fields);
    XSFLIB_CHECK(layout.sequences.size() == 2 && alone.sequences.size() == 1 && layout.group_files.size() == 1);
    if (layout.sequences.size() != 2 || alone.sequences.size() != 1 || layout.group_files.size() != 1)
    {
        return;
    }

    const ntdlib::commands::Sequence& only = layout.sequences[1];
    XSFLIB_CHECK(layout.sequences[0] == alone.sequences[0] && only.items.size() == 2);
    XSFLIB_CHECK(only.labels.size() == 1 && only.labels[0].name == "Only" && only.labels[0].item == 0);
    const GroupFileLayout& group_file = layout.group_files[0];
    XSFLIB_CHECK((SequencesOf(group_file.pieces) == std::vector<uint32_t>{0, 1}));
    XSFLIB_CHECK(Join(layout) == beside.archive && JoinGroupFiles(layout) == beside.group_files);
    const auto holds = [&](const std::vector<uint8_t>& bytes)
    {
        return std::ranges::find(group_file.pieces, Piece{bytes}) != group_file.pieces.end();
    };
    XSFLIB_CHECK(holds({1, 2, 3, 4, 5}) && holds({6, 7, 8}) &&
                 !holds(sar_files::Sequence(flavor, kOther, {{"Only", 0}})));
    for (const Field& field : group_file.fields)
    {
        XSFLIB_CHECK(!field.from.item && !field.to.item);
    }

    // More commands make the sequence file longer in the archive and in the group's file, and the file that only the
    // group's file holds longer there. The group's tables follow.
    Layout longer = layout;
    Insert(longer, 0, 1, 20, 0);
    Insert(longer, 1, 1, 10, 0);
    const ntdlib::sar::SoundArchive read = ReadWithGroupFiles(longer);
    const std::vector<FileCopy> copies =
        CheckedFileCopies(flavor, longer.sequences, longer.pieces, longer.fields, longer.group_files, 0);
    XSFLIB_CHECK(copies.size() == 2 && read.GroupErrors().empty());
    if (copies.size() == 2)
    {
        XSFLIB_CHECK(copies[0].bytes == FileOf(read, 0) && copies[1].bytes == copies[0].bytes);
        XSFLIB_CHECK(!copies[0].group_file && copies[1].group_file == 0u);
        XSFLIB_CHECK(copies[0].bytes.size() > FileOf(Read(beside.archive, flavor), 0).size());
    }
    XSFLIB_CHECK(FileOf(read, 2) == std::vector<uint8_t>({6, 7, 8}));
    std::vector<uint8_t> longer_other;
    for (int i = 0; i < 11; ++i)
    {
        longer_other.insert(longer_other.end(), kOther.begin(), kOther.begin() + 2);
    }
    longer_other.push_back(0xFF);
    XSFLIB_CHECK(FileOf(read, 3) == sar_files::Sequence(flavor, longer_other, {{"Only", 0}}));
}

// ReplaceFile gives the new bytes to each copy, in the archive and in the group's file. A file that only the group's
// file holds takes them there, and the archive's pieces stay. A sequence file that only the group's file holds is a
// piece of its sequence there, and takes no bytes. FileCopies gives the copies in the group's file after the archive's.
void TestGroupFileReplacement(Flavor flavor)
{
    const Beside beside = ArchiveBeside(flavor, sar_files::Sequence(flavor, kSong, {{"Song", 0}}));
    const Layout layout = ntdlib::sar::Cut(beside.archive, beside.group_files, OptionsFor(flavor));
    const std::vector<uint8_t> kLonger(40, 0x5A);
    const auto replaced = [&](uint32_t file, const std::vector<uint8_t>& bytes)
    {
        const ntdlib::sar::ReplacedPieces pieces =
            CheckedReplaceFile(flavor, layout.sequences, layout.pieces, layout.fields, layout.group_files, file, bytes);
        Layout with = layout;
        with.pieces = pieces.pieces;
        for (std::size_t g = 0; g < with.group_files.size() && g < pieces.group_files.size(); ++g)
        {
            with.group_files[g].pieces = pieces.group_files[g];
        }

        return with;
    };
    const auto copies_of = [flavor](const Layout& with, uint32_t file)
    {
        return CheckedFileCopies(flavor, with.sequences, with.pieces, with.fields, with.group_files, file);
    };

    const Layout both = replaced(1, kLonger);
    const Layout only = replaced(2, kLonger);

    // With the bytes of each copy, the copy in the group's file takes other bytes than the archive's.
    const std::vector<uint8_t> kShorter = {4, 3};
    const ntdlib::sar::ReplacedPieces by_copy =
        CheckedReplaceFile(flavor, layout.sequences, layout.pieces, layout.fields, layout.group_files, 1,
                           [&](const FileCopy& copy) { return copy.group_file ? kShorter : kLonger; });
    Layout each = layout;
    each.pieces = by_copy.pieces;
    each.group_files[0].pieces = by_copy.group_files.at(0);
    const std::vector<FileCopy> each_copies = copies_of(each, 1);
    XSFLIB_CHECK(each_copies.size() == 2 && FileOf(ReadWithGroupFiles(each), 1) == kLonger);
    if (each_copies.size() == 2)
    {
        XSFLIB_CHECK(each_copies[0].bytes == kLonger && each_copies[1].bytes == kShorter);
    }
    const std::vector<FileCopy> copies = copies_of(both, 1);
    const std::vector<FileCopy> only_copies = copies_of(only, 2);

    XSFLIB_CHECK(FileOf(ReadWithGroupFiles(both), 1) == kLonger && FileOf(ReadWithGroupFiles(only), 2) == kLonger);
    XSFLIB_CHECK(only.pieces == layout.pieces);
    XSFLIB_CHECK(copies.size() == 2 && only_copies.size() == 1 && copies_of(layout, 9).empty());
    if (copies.size() == 2 && only_copies.size() == 1)
    {
        XSFLIB_CHECK(!copies[0].group_file && copies[0].bytes == kLonger && copies[1].bytes == kLonger);
        XSFLIB_CHECK(copies[1].group_file == 0u && !copies[1].group);
        XSFLIB_CHECK(only_copies[0].group_file == 0u && only_copies[0].bytes == kLonger);
    }

    XSFLIB_CHECK(ErrorOf<std::invalid_argument>([&] { replaced(9, kLonger); }) == "the archive holds no file 9");
    XSFLIB_CHECK(ErrorOf<std::invalid_argument>([&] { replaced(0, kLonger); }) ==
                 "a copy of file 0 isn't a piece of its own");
    XSFLIB_CHECK(ErrorOf<std::invalid_argument>([&] { replaced(3, kLonger); }) ==
                 "a copy of file 3 in group file 0 isn't a piece of its own");
    Layout unfollowed = layout;
    unfollowed.group_files[0].fields.clear();
    const auto replace = [&]
    {
        CheckedReplaceFile(flavor, unfollowed.sequences, unfollowed.pieces, unfollowed.fields, unfollowed.group_files,
                           2, kLonger);
    };
    XSFLIB_CHECK(ErrorOf<std::invalid_argument>(replace) ==
                 "the tables of group file 0 don't follow the new bytes of file 2");
}

// A group's file that isn't one of the console's stays one run. A copy with other bytes than the archive's keeps the
// sequence file in the bytes, in the archive and in the group's file. So does a field of the group's file that points
// inside its copy. The archive's other files stay runs of their own. The sequence file that only the group's file holds
// still becomes a sequence.
void TestOtherGroupFiles(Flavor flavor)
{
    // The group's file gives file 1 a place 4 bytes into the copy of the sequence file. INFO's second reference leads
    // to file 1's entry. The entry gives the place 8 bytes in.
    Beside inside = ArchiveBeside(flavor, sar_files::Sequence(flavor, kSong, {{"Song", 0}}));
    std::vector<uint8_t>& group = inside.group_files[0];
    const xsflib::Reader g(group, flavor == Flavor::kCafe);
    const std::size_t body = g.U32(0x18) + 8;
    const uint32_t song = g.U32(body + g.U32(body + 8) + 8);
    uint8_t* field = &group[body + g.U32(body + 16) + 8];
    flavor == Flavor::kCafe ? xsflib::StoreBe32(field, song + 4) : xsflib::StoreLe32(field, song + 4);
    const Layout kept_out = ntdlib::sar::Cut(inside.archive, inside.group_files, OptionsFor(flavor));

    XSFLIB_CHECK(kept_out.sequences.size() == 1 && SequencesOfPieces(kept_out).empty() && kept_out.pieces.size() > 1);
    XSFLIB_CHECK(Join(kept_out) == inside.archive && JoinGroupFiles(kept_out) == inside.group_files);

    const Beside beside = ArchiveBeside(flavor, sar_files::Sequence(flavor, kOther, {{"Song", 0}}));
    const Layout other = ntdlib::sar::Cut(beside.archive, beside.group_files, OptionsFor(flavor));
    const std::vector<std::vector<uint8_t>> kJunk = {{1, 2, 3}, {}};
    const Layout one_run = ntdlib::sar::Cut(beside.archive, kJunk, OptionsFor(flavor));
    const Layout alone = Cut(beside.archive, flavor);

    XSFLIB_CHECK(other.sequences.size() == 1 && SequencesOfPieces(other).empty());
    XSFLIB_CHECK(Join(other) == beside.archive && JoinGroupFiles(other) == beside.group_files);
    XSFLIB_CHECK(one_run.pieces == alone.pieces && one_run.fields == alone.fields && one_run.group_files.size() == 2);
    if (one_run.group_files.size() == 2)
    {
        XSFLIB_CHECK((one_run.group_files[0].pieces == std::vector<Piece>{Piece{kJunk[0]}}));
        XSFLIB_CHECK(one_run.group_files[0].fields.empty() && one_run.group_files[1].pieces.empty());
    }
    XSFLIB_CHECK(JoinGroupFiles(one_run) == kJunk);

    // A group's file of another console stays one run too.
    const Flavor console = flavor == Flavor::kNx ? Flavor::kCafe : Flavor::kNx;
    const std::vector<std::vector<uint8_t>> foreign = {sar_files::Group(console, {{1, {1, 2, 3, 4, 5}}})};
    const Layout foreign_run = ntdlib::sar::Cut(beside.archive, foreign, OptionsFor(flavor));
    XSFLIB_CHECK(foreign_run.group_files.size() == 1 && JoinGroupFiles(foreign_run) == foreign);
    if (foreign_run.group_files.size() == 1)
    {
        XSFLIB_CHECK((foreign_run.group_files[0].pieces == std::vector<Piece>{Piece{foreign[0]}}));
    }
}

// An archive whose sequence file only the two group files beside it hold, with the same bytes in each. Entry starts
// inside it, at offset 5. Another sequence file that only the group files hold has other bytes in each. The archive
// holds one sequence file of its own.
Beside ArchiveWithGroupSequences(Flavor flavor)
{
    const std::vector<uint8_t> song = sar_files::Sequence(flavor, kSong, {{"Song", 0}});
    sar_files::ArchiveSpec spec;
    spec.sounds = {{.name = "Archived", .file = 0},
                   {.name = "Song", .file = 1},
                   {.name = "Entry", .file = 1, .start_offset = 5},
                   {.name = "Other", .file = 2}};
    spec.players = {{"PLAYER", 1}};
    spec.groups = {{"FIRST", ntdlib::sar::kExternalGroupFile}, {"SECOND", ntdlib::sar::kExternalGroupFile}};
    spec.files = {
        {.bytes = sar_files::Sequence(flavor, kOther, {{"Archived", 0}})}, {.group_only = true}, {.group_only = true}};

    return {sar_files::Archive(flavor, spec),
            {sar_files::Group(flavor, {{1, song}, {2, sar_files::Sequence(flavor, kOther, {{"Other", 0}})}}),
             sar_files::Group(flavor, {{1, song}, {2, sar_files::Sequence(flavor, kSong, {{"Other", 0}})}})}};
}

// The sequence file that only the group files hold becomes a sequence after the archive's, with a piece in each group
// file. The field of Entry's start names two items of the sequence: its first, and the item at offset 5. The sequence
// file with other bytes in each group file stays in their bytes. Each joins to give its bytes back. More commands
// before the start make both copies longer, the group files' tables follow, and Entry's start moves with its item. Join
// refuses a field that names items of a sequence and anything else, a sequence missing from the layout, and an item
// past the sequence's end.
void TestGroupFileSequences(Flavor flavor)
{
    const Beside beside = ArchiveWithGroupSequences(flavor);
    const Layout layout = ntdlib::sar::Cut(beside.archive, beside.group_files, OptionsFor(flavor));
    XSFLIB_CHECK(layout.sequences.size() == 2 && layout.group_files.size() == 2);
    if (layout.sequences.size() != 2 || layout.group_files.size() != 2)
    {
        return;
    }

    XSFLIB_CHECK((SequencesOfPieces(layout) == std::vector<uint32_t>{0}));
    XSFLIB_CHECK((SequencesOf(layout.group_files[0].pieces) == std::vector<uint32_t>{1}));
    XSFLIB_CHECK((SequencesOf(layout.group_files[1].pieces) == std::vector<uint32_t>{1}));
    XSFLIB_CHECK(layout.sequences[1].items.size() == 5 && layout.sequences[1].labels.size() == 1);
    const auto holds = [](const GroupFileLayout& group_file, const std::vector<uint8_t>& bytes)
    {
        return std::ranges::find(group_file.pieces, Piece{bytes}) != group_file.pieces.end();
    };
    XSFLIB_CHECK(holds(layout.group_files[0], sar_files::Sequence(flavor, kOther, {{"Other", 0}})));
    XSFLIB_CHECK(holds(layout.group_files[1], sar_files::Sequence(flavor, kSong, {{"Other", 0}})));
    XSFLIB_CHECK(Join(layout) == beside.archive && JoinGroupFiles(layout) == beside.group_files);

    const auto names_sequence = [](const Field& field)
    {
        return field.from.sequence || field.to.sequence;
    };
    XSFLIB_CHECK(std::ranges::count_if(layout.fields, names_sequence) == 1);
    const auto start = std::ranges::find_if(layout.fields, names_sequence);
    if (start == layout.fields.end())
    {
        return;
    }
    XSFLIB_CHECK((start->from == ntdlib::sar::Place{1, 0, true, true}));
    XSFLIB_CHECK((start->to == ntdlib::sar::Place{1, 3, true, true}));
    for (const GroupFileLayout& group_file : layout.group_files)
    {
        for (const Field& field : group_file.fields)
        {
            XSFLIB_CHECK(!names_sequence(field));
        }
    }

    // Ten volumes before the note: 20 more bytes before Entry's start.
    Layout longer = layout;
    Insert(longer, 1, 1, 10, 0);
    const ntdlib::sar::SoundArchive read = ReadWithGroupFiles(longer);
    const std::vector<FileCopy> copies =
        CheckedFileCopies(flavor, longer.sequences, longer.pieces, longer.fields, longer.group_files, 1);
    std::vector<uint8_t> longer_song;
    for (int i = 0; i < 11; ++i)
    {
        longer_song.insert(longer_song.end(), kSong.begin(), kSong.begin() + 2);
    }
    longer_song.insert(longer_song.end(), kSong.begin() + 2, kSong.end());
    const std::vector<uint8_t> longer_file = sar_files::Sequence(flavor, longer_song, {{"Song", 0}});
    XSFLIB_CHECK(read.GroupErrors().empty() && FileOf(read, 1) == longer_file);
    XSFLIB_CHECK(read.Sounds().size() == 4 && read.Sounds()[2].start_offset == 25);
    XSFLIB_CHECK(copies.size() == 2 && Join(longer).size() == beside.archive.size());
    for (const FileCopy& copy : copies)
    {
        XSFLIB_CHECK(copy.group_file && copy.bytes == longer_file);
    }

    // Fields that Join refuses.
    const auto refusal = [&](const auto& change)
    {
        Layout refused = layout;
        change(*std::ranges::find_if(refused.fields, names_sequence));

        return ErrorOf<std::invalid_argument>([&] { Join(refused); });
    };
    XSFLIB_CHECK(refusal([](Field& field) { field.to = ntdlib::sar::Place{0, 0, true}; }) ==
                 "a field's places name items of a sequence and something else");
    XSFLIB_CHECK(refusal([](Field& field) { field.to.piece = 0; }) ==
                 "a field's places name items of a sequence and something else");
    XSFLIB_CHECK(refusal([](Field& field) { field.from.item = false; }) ==
                 "a field's places name items of a sequence and something else");
    XSFLIB_CHECK(refusal([](Field& field) { field.from.piece = field.to.piece = 2; }) ==
                 "a place names sequence 2, and there are 2");
    XSFLIB_CHECK(refusal([](Field& field) { field.to.offset = 6; }) ==
                 "a place names item 6, past the end of sequence 1");
    XSFLIB_CHECK(refusal([](Field& field) { field.at.sequence = true; }) == "a field lies outside a run of bytes");
}

// A byte other than zero in the padding after the group file's copy of the sequence file keeps the sequence file in the
// bytes, in the archive and in the group's file. The Switch's groups start each copy on a multiple of 64 bytes, and
// zeros pad the sequence file of 160 bytes. The Wii U's start each copy on a multiple of 32 bytes.
void TestGroupFilePadding()
{
    const std::vector<uint8_t> song = sar_files::Sequence(Flavor::kNx, kSong, {{"Song", 0}});
    sar_files::ArchiveSpec spec;
    spec.sounds = {{.name = "Song", .file = 0}};
    spec.players = {{"PLAYER", 1}};
    spec.groups = {{"GROUP", ntdlib::sar::kExternalGroupFile}};
    spec.files = {{.bytes = song}, {.bytes = {1, 2, 3, 4, 5}}};
    const std::vector<uint8_t> archive = sar_files::Archive(Flavor::kNx, spec);
    std::vector<std::vector<uint8_t>> group_files = {
        sar_tools::Group(Flavor::kNx, {.files = {{0, song}, {1, std::vector<uint8_t>{1, 2, 3, 4, 5}}}})};
    const Layout zeros = ntdlib::sar::Cut(archive, group_files, OptionsFor(Flavor::kNx));
    XSFLIB_CHECK(song.size() % 64 == 32 && zeros.group_files.size() == 1);
    if (zeros.group_files.size() != 1)
    {
        return;
    }
    XSFLIB_CHECK((SequencesOf(zeros.group_files[0].pieces) == std::vector<uint32_t>{0}));

    const xsflib::Reader g(group_files[0], false);
    const std::size_t info = g.U32(0x18) + 8;
    const std::size_t end = g.U32(0x24) + 8 + g.U32(info + g.U32(info + 8) + 8) + song.size();
    group_files[0].at(end) = 0xFF;
    const Layout layout = ntdlib::sar::Cut(archive, group_files, OptionsFor(Flavor::kNx));
    XSFLIB_CHECK(layout.sequences.empty() && SequencesOfPieces(layout).empty() && layout.group_files.size() == 1);
    if (layout.group_files.size() == 1)
    {
        XSFLIB_CHECK(SequencesOf(layout.group_files[0].pieces).empty());
    }
    XSFLIB_CHECK(Join(layout) == archive && JoinGroupFiles(layout) == group_files);
}

// The 3DS and the Wii U start each copy in a group's file on a multiple of 32 bytes. INFX follows the last copy on the
// next such multiple. In this group's file, every copy starts on a multiple of 64 bytes. The last copy ends 32 bytes
// past such a multiple, and INFX starts right there. The cut still pads each copy to 32 bytes. Each copy becomes a run
// of its own. The last copy's file then takes new bytes. The group's file comes out as the tools lay it out with them.
// `version` gives the group file's version. On the 3DS, version 1.1.0.0 holds INFX.
void TestGroupFileCopiesOn64(Flavor flavor, uint32_t version)
{
    // Three files that only the group holds. INFO takes 96 bytes. The first copy then starts at 192. The copies take
    // 64, 128 and 96 bytes.
    sar_files::ArchiveSpec spec;
    spec.sounds = {{.name = "Song", .file = 0}};
    spec.players = {{"PLAYER", 1}};
    spec.groups = {{"GROUP", ntdlib::sar::kExternalGroupFile}};
    spec.files = {{.bytes = sar_files::Sequence(flavor, kSong, {{"Song", 0}})},
                  {.group_only = true},
                  {.group_only = true},
                  {.group_only = true}};
    const std::vector<uint8_t> archive = sar_files::Archive(flavor, spec);
    const std::vector<ntdlib::sar::GroupMember> members = {
        {1, std::vector<uint8_t>(64, 0x11)}, {2, std::vector<uint8_t>(128, 0x22)}, {3, std::vector<uint8_t>(96, 0x33)}};
    const std::vector<ntdlib::sar::GroupItem> items = {{ntdlib::sar::ItemId(ntdlib::sar::kSoundItem, 0)}};
    const std::vector<std::vector<uint8_t>> group_files = {
        ntdlib::sar::GroupWith(ntdlib::sar::EmptyGroupFile(flavor, version), flavor, members, items)};
    const std::vector<uint8_t>& group_file = group_files[0];

    // Every copy starts on a multiple of 64 bytes. The last copy ends 32 bytes past such a multiple. INFX starts there.
    const std::vector<ntdlib::sar::GroupCopy> copies = ntdlib::sar::GroupCopies(group_file, flavor);
    XSFLIB_CHECK(copies.size() == members.size());
    if (copies.size() != members.size())
    {
        return;
    }
    const std::string_view bytes(reinterpret_cast<const char*>(group_file.data()), group_file.size());
    const std::size_t end = copies.back().start + copies.back().size;
    XSFLIB_CHECK(std::ranges::all_of(copies, [](const ntdlib::sar::GroupCopy& copy) { return copy.start % 64 == 0; }));
    XSFLIB_CHECK(end % 64 == 32 && end + 4 <= bytes.size() && bytes.substr(end, 4) == "INFX");

    const Layout layout = ntdlib::sar::Cut(archive, group_files, OptionsFor(flavor));

    // Each copy is a run of its own, with padding to 32 bytes after it.
    XSFLIB_CHECK(layout.group_files.size() == 1);
    if (layout.group_files.size() != 1)
    {
        return;
    }
    const std::vector<Piece>& pieces = layout.group_files[0].pieces;
    const std::vector<std::size_t> starts = ntdlib::sar::Starts(group_file, flavor, pieces);
    const auto alone = [&](const ntdlib::sar::GroupCopy& copy)
    {
        const std::vector<uint8_t> copied(group_file.begin() + static_cast<std::ptrdiff_t>(copy.start),
                                          group_file.begin() + static_cast<std::ptrdiff_t>(copy.start + copy.size));
        for (std::size_t i = 0; i + 1 < pieces.size(); ++i)
        {
            if (pieces[i] == Piece{copied} && starts[i] == copy.start && pieces[i + 1] == Piece{Padding{32}})
            {
                return true;
            }
        }

        return false;
    };
    const auto runs = static_cast<std::size_t>(std::ranges::count_if(copies, alone));
    XSFLIB_CHECK(runs == copies.size());
    XSFLIB_CHECK(Join(layout) == archive && JoinGroupFiles(layout) == group_files);
    if (runs != copies.size())
    {
        return;
    }

    // The last copy's file takes 100 bytes. The archive's pieces stay.
    const uint32_t file = copies.back().file;
    const std::vector<uint8_t> kLonger(100, 0x44);
    const ntdlib::sar::ReplacedPieces replaced =
        CheckedReplaceFile(flavor, layout.sequences, layout.pieces, layout.fields, layout.group_files, file, kLonger);
    Layout with = layout;
    with.pieces = replaced.pieces;
    with.group_files[0].pieces = replaced.group_files.at(0);
    const std::vector<std::vector<uint8_t>> joined = JoinGroupFiles(with);
    const std::vector<ntdlib::sar::GroupMember> longer = {{file, kLonger}};

    XSFLIB_CHECK(with.pieces == layout.pieces && FileOf(ReadWithGroupFiles(with), file) == kLonger);
    XSFLIB_CHECK(joined.size() == 1);
    if (joined.size() == 1)
    {
        const ntdlib::sar::GroupContents contents = ntdlib::sar::ReadGroupFile(joined[0], flavor);
        XSFLIB_CHECK(contents.files.size() == members.size() && contents.files.back().copy == kLonger);
        XSFLIB_CHECK(joined[0] == ntdlib::sar::GroupWithCopies(group_file, flavor, longer));
    }
}

// An archive with a group whose file the cut can't read stays one run. So does each group file beside it, and an empty
// group file gives no pieces.
void TestOneRun(Flavor flavor)
{
    sar_files::ArchiveSpec spec;
    spec.sounds = {{.name = "Song", .file = 0}};
    spec.players = {{"PLAYER", 1}};
    spec.groups = {{"GROUP", 1}};
    spec.files = {{.bytes = sar_files::Sequence(flavor, kSong, {{"Song", 0}})}, {.bytes = {1, 2, 3, 4, 5}}};
    const std::vector<uint8_t> archive = sar_files::Archive(flavor, spec);
    const std::vector<std::vector<uint8_t>> group_files = {
        sar_files::Group(flavor, {{0, sar_files::Sequence(flavor, kSong, {{"Song", 0}})}}), {}};
    const Layout layout = ntdlib::sar::Cut(archive, group_files, OptionsFor(flavor));

    XSFLIB_CHECK((layout.pieces == std::vector<Piece>{Piece{archive}}) && layout.sequences.empty());
    XSFLIB_CHECK(layout.fields.empty() && layout.group_files.size() == 2);
    if (layout.group_files.size() == 2)
    {
        XSFLIB_CHECK((layout.group_files[0].pieces == std::vector<Piece>{Piece{group_files[0]}}));
        XSFLIB_CHECK(layout.group_files[0].fields.empty() && layout.group_files[1].pieces.empty());
    }
    XSFLIB_CHECK(Join(layout) == archive && JoinGroupFiles(layout) == group_files);
}

// A join with the encodings of the sequences gives the archive. It refuses an encoding of another kind of archive, and
// a missing one. A sequence that can't be encoded and that nothing names leaves a join of the sequences alone.
// EncodeSequence refuses it.
void TestEncodings(Flavor flavor)
{
    const std::vector<uint8_t> archive = Archive(flavor);
    const Layout layout = Cut(archive, flavor);
    const layout_encodings::Encodings encodings(flavor, layout.sequences);
    const std::vector<const ntdlib::sar::EncodedSequence*>& given = encodings.Given();
    XSFLIB_CHECK(ntdlib::sar::Join(flavor, given, layout.pieces, layout.fields) == archive);

    // The Wii U's sequences take big-endian arguments, and the 3DS's and the Switch's little-endian ones.
    const Flavor other = flavor == Flavor::kCafe ? Flavor::kCtr : Flavor::kCafe;
    const ntdlib::sar::EncodedSequence other_encoding = ntdlib::sar::EncodeSequence(other, layout.sequences[0]);
    std::vector<const ntdlib::sar::EncodedSequence*> with_other = given;
    with_other[0] = &other_encoding;
    XSFLIB_CHECK(
        ErrorOf<std::invalid_argument>([&] { ntdlib::sar::Join(flavor, with_other, layout.pieces, layout.fields); }) ==
        "sequence 0 is encoded for another kind of archive than the join's");
    std::vector<const ntdlib::sar::EncodedSequence*> missing = given;
    missing[1] = nullptr;
    XSFLIB_CHECK(ErrorOf<std::invalid_argument>(
                     [&] { ntdlib::sar::FileCopies(flavor, missing, layout.pieces, layout.fields, 1); }) ==
                 "sequence 1 has no encoding");

    ntdlib::commands::Sequence past_end;
    past_end.labels.push_back({"Past", 1});
    Layout unnamed = layout;
    unnamed.sequences.push_back(past_end);
    XSFLIB_CHECK(Join(unnamed) == archive);
    XSFLIB_CHECK(ErrorOf<std::invalid_argument>([&] { ntdlib::sar::EncodeSequence(flavor, past_end); }) ==
                 "label Past is past the end");

    // A sequence that a piece names refuses a label past the end, with a name or without one.
    Layout named = layout;
    named.sequences[0].labels = {{"Past", 99}};
    XSFLIB_CHECK(ErrorOf<std::invalid_argument>([&] { Join(named); }) == "sequence 0: label Past is past the end");
    named.sequences[0].labels = {{"", 99}, {"B", 0}};
    XSFLIB_CHECK(ErrorOf<std::invalid_argument>([&] { Join(named); }) == "sequence 0: label  is past the end");
    XSFLIB_CHECK(ErrorOf<std::invalid_argument>([&] { ntdlib::sar::EncodeSequence(flavor, named.sequences[0]); }) ==
                 "label  is past the end");
}

} // namespace

int main()
{
    for (const Flavor flavor : {Flavor::kCtr, Flavor::kCafe, Flavor::kNx})
    {
        TestCut(flavor);
        TestEdits(flavor);
        TestStarts(flavor);
        TestStartFields(flavor);
        TestRefusals(flavor);
        TestBytes(flavor);
        TestKnown(flavor);
        TestTableValues(flavor);
        TestValuePlaces(flavor);
        TestFiles(flavor);
        TestFilesInGroups(flavor);
        TestFileRefusals(flavor);
        TestFileCopies(flavor);
        TestCopyBytes(flavor);
        TestLastFiles(flavor);
        TestGroupFiles(flavor);
        TestGroupFileReplacement(flavor);
        TestOtherGroupFiles(flavor);
        TestGroupFileSequences(flavor);
        TestOneRun(flavor);
        TestEncodings(flavor);
    }
    TestGroupFilePadding();
    TestGroupFileCopiesOn64(Flavor::kCafe, 0x00010000);
    TestGroupFileCopiesOn64(Flavor::kCtr, 0x01010000);

    return xsflib::testing::Summary("Layout");
}
