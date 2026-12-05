// SPDX-License-Identifier: MIT

// The performance of a piece of Krawall for an editor. The model of the player with a console's mixer
// (ntdlib::krawall::Player) plays the piece as ConvertPiece() does. The performance contains the notes of the MIDI file
// that ConvertPiece() writes, each with the row's entry that started it. It also contains the stretches of rows that
// the module played, and the changes of each channel's volume and pan.

#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "xsflib/mapped_bytes.h"

#include "ntdlib/krawall/module.h"
#include "ntdlib/sequence_export/krawall/convert.h"
#include "ntdlib/sequence_export/performance.h"
#include "ntdlib/sequence_export/performance_base.h"

namespace ntdlib::sequence_export::krawall
{

// A recorded piece: PerformanceBase, with the records for an editor.
//
// The ticks are the MIDI file's: a tick of the player's takes the MIDI ticks that the conversion's timing gives it. The
// module's first 16 channels play on the tracks of the same numbers. A preset is the note's program in the conversion:
// a sample and the point it starts from. Every note has the velocity 127. The channel's levels give its loudness.
// Offsets count from `base`, the address of the module's first pattern. ntdlib::krawall::DecodeModuleSequence decodes
// the bytes from there, and ntdlib::krawall::SequenceOfSong gives the sequence. The addresses are in the bytes that the
// player reads.
struct Performance : ntdlib::sequence_export::PerformanceBase
{
    uint32_t base = 0;

    // Each track's stretches of rows, in the order that they played, and the entry of each note, at the note's ID less
    // 1 (TrackEvent::note). Every channel plays the module's rows. Each track that the module's channels reach
    // therefore contains the same stretches. Each row that played is a stretch, at the row's tick. A row's speed sets
    // its length, and a speed effect can change it within a pattern. A stretch then contains its row's entries and the
    // wait that ends the row. A row that the rows reach out of turn (at an order's end, a break, a jump, a pattern loop
    // or the module's restart) has Entry::kJump when it comes later than the row before, and Entry::kLoop when it
    // doesn't. Every other row has Entry::kOpen. `first` gives the offset of the item that contains the row's first
    // byte. `last` gives the offset of the item that contains the 0 that ends the row: a row's 0 is in a wait. The
    // player has no calls: each stretch's depth is 0. A note's offset is that of the byte of flags of its channel's
    // entry, where an item starts. `note_commands[i].stretch` names the note's row in the stretches of the note's
    // track.
    std::array<std::vector<ntdlib::sequence_export::Stretch>, 16> stretches;
    std::vector<ntdlib::sequence_export::NoteCommand> note_commands;

    // Each track's changes of its channel's volume (Mix::kVolume, from 0 to 64) and pan (Mix::kPan, from -64 for the
    // left to 64 for the right), as the player keeps them after a tick, in the order of their ticks. The changes at
    // tick 0 give the values after the first tick. The volume is the one that notes, the volume column and the volume
    // effects set. The module's global volume, the envelopes and the tremolo don't count.
    std::array<std::vector<ntdlib::sequence_export::MixChange>, 16> mix;
};

// Plays `piece`, the piece of sequence `sequence`, as ConvertPiece() does with `options`, and records its performance.
// The model that `make_player` makes plays the bytes of `image`. Each note of the MIDI file that ConvertPiece() writes
// is a note of the performance. A module that can't be read gives a performance without tracks, with a warning. A
// piece that plays no note gives a performance with no notes, and its stretches and its mix stay. The notes of the
// channels past the 16th are left out, with a warning.
Performance PerformPiece(const MakePlayer& make_player, xsflib::MappedBytes image,
                         const ntdlib::krawall::PlayerInfo& info, const ntdlib::krawall::ModuleSong& piece,
                         int sequence, const ConvertOptions& options);

} // namespace ntdlib::sequence_export::krawall
