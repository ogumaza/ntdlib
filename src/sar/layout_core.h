// SPDX-License-Identifier: MIT

// The cutting and joining of sar/layout.h for any kind of NintendoWare archive: the CSAR and FSAR archives of the 3DS,
// the Wii U and the Switch (sar/layout.h), and the RSAR archives of the Wii (rsar/layout.h). Each kind reads the
// structure of its archives by its rules: where its files are, the fields of its tables that hold their offsets and
// sizes, and the sequence sounds' starts. A Container gives the rest that differs between the kinds: the magic of its
// sequence files, its byte order, the grammar of its bytecode, and the reader and the writer of its sequence files.
// These functions do the rest of the work by the rules that sar/layout.h states.

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "ntdlib/commands/sequence.h"
#include "ntdlib/nwsnd/commands.h"
#include "ntdlib/sar/layout.h"

namespace ntdlib::sar::core
{

// A file of the archive, in its FILE block or in a group there: its file ID, where it starts and its size.
struct Location
{
    uint32_t file = 0;
    std::size_t start = 0;
    std::size_t size = 0;
};

// The bytes of `location` that `archive` holds: all of them, or those before its end.
inline std::span<const uint8_t> BytesOf(std::span<const uint8_t> archive, const Location& location)
{
    const std::size_t start = std::min(location.start, archive.size());

    return archive.subspan(start, std::min(location.size, archive.size() - start));
}

// A field of the archive's tables, with positions from the archive's start: the field, and the distance it holds. A
// size's distance ends where a range that starts at `from` ends. Any other distance ends where something starts.
struct Distance
{
    std::size_t at = 0;
    std::size_t from = 0;
    std::size_t to = 0;
    bool size = false;
};

// A sequence sound's start in its file's bytecode, and where the archive's tables hold it. A sound without the option
// starts at 0.
struct Start
{
    uint32_t file = 0;
    uint32_t offset = 0;
    std::optional<std::size_t> at = std::nullopt;
};

// What the cutter reads of an archive's tables.
struct Structure
{
    std::vector<Location> files;
    std::vector<Distance> distances;
    std::vector<Start> starts;
};

// A file that a cut takes: the archive, or a group file beside it. Its bytes, and what the cutter reads of its tables.
struct Source
{
    std::span<const uint8_t> bytes;
    Structure structure;
};

// A sequence file in parts: its version, its bytecode with the zeros that pad it, and its labels in the file's order.
struct SequenceParts
{
    uint32_t version = 0;
    std::vector<uint8_t> data;
    std::vector<nwsnd::LabelOffset> labels;
};

// A sequence file as a writer lays it out: its bytes, and where its bytecode starts in them.
struct WrittenFile
{
    std::vector<uint8_t> bytes;
    std::size_t bytecode = 0;
};

// The rules of a kind of archive.
struct Container
{
    std::array<char, 4> sequence_magic{}; // the first 4 bytes of a sequence file
    bool big_endian = false;              // the byte order of the tables' fields
    nwsnd::Grammar grammar;               // the rules by which the console reads the sequences' bytecode
    std::size_t size_field = 0x0C;        // where a sequence file's header holds the file's size, in 32 bits

    // The largest alignment that padding keeps. A cut pads each file to the largest power of 2 up to this that every
    // file's start keeps.
    std::size_t most_alignment = 64;

    // Reads a sequence file. Throws xsflib::FormatError for a file that isn't one of the kind's sequence files.
    std::function<SequenceParts(std::span<const uint8_t>)> read;

    // Lays a sequence file out from its parts, as the kind's tools do.
    std::function<WrittenFile(const SequenceParts&)> write;
};

// The pieces of a cut: the sequences, the archive's pieces and fields, and the pieces and fields of each group file.
struct Cutting
{
    std::vector<commands::Sequence> sequences;
    std::vector<Piece> pieces;
    std::vector<Field> fields;
    std::vector<GroupFileLayout> group_files;
};

// Cuts `sources`, the archive and the group files beside it, by their structures and the rules of `container`. A
// sequence file of `known` takes the commands that `known` gives it where they give its bytes back (sar::Cut). Throws
// xsflib::FormatError for a field that the pieces can't place.
Cutting CutBy(std::span<const Source> sources, const Container& container, const KnownSequences& known = {});

// What ntdlib reads of an EncodedSequence, and the encoding that keeps a label past the end for a join's message.
struct EncodedSequenceAccess
{
    // `sequence` encoded by `grammar`. A label past the end stays out of the labels, and the encoding keeps its name.
    // Throws std::invalid_argument as nwsnd::EncodeSequence does.
    static EncodedSequence Encode(const commands::Sequence& sequence, const nwsnd::Grammar& grammar);

    static const std::vector<uint8_t>& Bytecode(const EncodedSequence& encoded);
    static const std::vector<uint32_t>& Offsets(const EncodedSequence& encoded);
    static const std::vector<nwsnd::LabelOffset>& Labels(const EncodedSequence& encoded);
    static const std::optional<std::string>& LabelPastEnd(const EncodedSequence& encoded);
    static const nwsnd::Grammar& GrammarOf(const EncodedSequence& encoded);
};

// `sequence` encoded by `grammar`, as EncodeSequence (sar/layout.h) gives it. Throws std::invalid_argument as
// nwsnd::EncodeSequence does, and for a label past the end.
EncodedSequence EncodeSequenceBy(const nwsnd::Grammar& grammar, const commands::Sequence& sequence);

// The encodings of a layout's sequences for its joins: those given, or else the sequences', each encoded when a piece
// or a field first names it. A sequence that nothing names is never encoded.
class Encodings
{
public:
    Encodings(const Container& container, std::span<const commands::Sequence> sequences);

    // Throws std::invalid_argument for a missing encoding and for one of another grammar than `container`'s.
    Encodings(const Container& container, EncodedSequences encoded);

    std::size_t Count() const;

    // The encoding of sequence `sequence`, below Count(). Throws std::invalid_argument as nwsnd::EncodeSequence does.
    const EncodedSequence& At(std::size_t sequence) const;

private:
    const nwsnd::Grammar& grammar_;
    std::span<const commands::Sequence> sequences_;
    EncodedSequences given_;
    mutable std::vector<std::optional<EncodedSequence>> made_; // the sequences' encodings, as they're made
};

// The archive's bytes from its pieces by the rules of `container`. Throws the exceptions of Join (sar/layout.h).
std::vector<uint8_t> JoinBy(const Container& container, std::span<const commands::Sequence> sequences,
                            std::span<const Piece> pieces, std::span<const Field> fields);

// The same, with the encodings of the sequences. Throws the exceptions of Join with encodings (sar/layout.h).
std::vector<uint8_t> JoinBy(const Container& container, EncodedSequences sequences, std::span<const Piece> pieces,
                            std::span<const Field> fields);

// The same, with `encodings`. The joins above make one.
std::vector<uint8_t> JoinBy(const Container& container, const Encodings& encodings, std::span<const Piece> pieces,
                            std::span<const Field> fields);

// Where each of `pieces` starts in `archive`, by the rules of `container`. Throws the exceptions of Starts
// (sar/layout.h).
std::vector<std::size_t> StartsBy(const Container& container, std::span<const uint8_t> archive,
                                  std::span<const Piece> pieces);

} // namespace ntdlib::sar::core
