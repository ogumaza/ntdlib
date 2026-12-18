// SPDX-License-Identifier: MIT

// The walk of a piece of Amaze Entertainment's module player: a run of the game's code (run.h) goes on a tick at a time
// until a tick comes back to an earlier tick's place in the song, and the song has played the loop between them as
// often as asked. A rip measures a piece's length with it (MeasurePiece), and a conversion records each tick of the
// stretch that it converts.
//
// A player ticks each time its counter of VBlanks against the tempo runs out: kTickUnits / tempo VBlanks a tick on
// average. The walk's time counts that average from the piece's first tick, in VBlanks. The sound work's entry of a
// tick (Tick::sound_work), counted from the first tick's, is that time rounded to a whole VBlank, from the counter's
// phase at the start.

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

#include "ntdlib/amaze/run.h"
#include "ntdlib/sequence_export/steps/module_loop.h"

namespace ntdlib::amaze
{

// The stretch of a piece that a walk covers, in the player's ticks from the piece's first.
using PiecePlan = ntdlib::sequence_export::steps::ModulePlan;

// How far a walk goes.
struct WalkOptions
{
    int loops = 1;             // the passes through the loop after its start, at least 1
    bool second_pass = false;  // the loop starts at the song's second pass through it, after a first pass
    uint64_t most_sound_works = 0; // the run's entries of the sound work (Run::SoundWorks) at the cut-off
};

// What a walk found.
using PieceWalk = ntdlib::sequence_export::steps::ModuleWalk;

// Walks `run` from its current state. A tick comes back to an earlier tick when it has the same Place. The loop
// starts at the earlier tick, or one pass later with `second_pass`. The walk then plays `loops` passes from the loop's
// start, and ends at the tick after them. A piece that ends ends at its last tick. One that neither ends nor loops ends
// at the cut-off. The walk reports each tick up to its end to `on_tick`, with the tick's time in VBlanks from the first
// tick and its number from the first tick.
PieceWalk WalkPiece(Run& run, const WalkOptions& options,
                    const std::function<void(const Tick& tick, double time, std::size_t number)>& on_tick);

// How long a piece plays, in VBlanks from its first tick. A piece that never ticks gives all zeros: not ended, not cut
// off and no pass.
struct PieceLength
{
    friend bool operator==(const PieceLength&, const PieceLength&) = default;

    uint64_t first_sound_work = 0; // the run's entries of the sound work before the first tick (Tick::sound_work)
    double intro = 0;        // to the loop's start, or to the last tick of a piece that ends
    double pass = 0;         // a pass through the loop, or 0 for a piece that ends
    bool ended = false;      // the piece ends
    bool cut_off = false;    // the piece plays on at the cut-off, with no loop found
};

// Walks a piece from the run's start to the end of its first pass through its loop, or to its end, up to the run's
// entry `most_sound_works` of the sound work.
PieceLength MeasurePiece(Run& run, uint64_t most_sound_works);

} // namespace ntdlib::amaze
