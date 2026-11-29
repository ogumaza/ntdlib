// SPDX-License-Identifier: MIT

// The walk of a Krawall piece: the player runs a frame at a time until a row comes back to an earlier row's place in
// the module, and the module has played the loop between them as often as asked. A rip measures a piece's length with
// it (MeasurePiece), and a conversion records each tick of the stretch that it converts.

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

#include "ntdlib/krawall/player.h"

namespace ntdlib::krawall
{

// The stretch of a piece that a walk covers, in the player's ticks from the piece's first.
struct PiecePlan
{
    bool loops = false;
    size_t loop_start = 0; // the first row whose place in the module comes back
    size_t loop_end = 0;   // where it comes back
    size_t end = 0;        // the last tick
};

// How far a walk goes.
struct WalkOptions
{
    int loops = 1;             // the passes through the loop after its start, at least 1
    bool second_pass = false;  // the loop starts at the module's second pass through it, after a first pass
    uint64_t most_samples = 0; // the mixer's samples after which the walk stops: the cut-off
};

// What a walk found.
struct PieceWalk
{
    PiecePlan plan;
    size_t ticks = 0;     // the ticks that the walk reported, up to and including the plan's end
    bool cut_off = false; // the piece plays on at the cut-off, with no loop found
};

// Walks `player` from its current state. A row comes back to an earlier row when it has the same order, row,
// pattern-loop state, speed and tempo. The loop starts at the earlier row, or one pass later with `second_pass`. The
// walk then plays `loops` passes from the loop's start, and ends at the tick after them. A piece that stops ends at its
// last tick. One that neither stops nor loops ends at the cut-off. The walk reports each tick up to its end to
// `on_tick`, with the tick's time in the mixer's samples from the start and its number from the piece's first tick.
// It replaces the player's hook of OnTick().
PieceWalk WalkPiece(Player& player, const WalkOptions& options,
                    const std::function<void(uint64_t time, size_t tick)>& on_tick);

// How long a piece plays, in the mixer's samples from the player's start. A piece that never ticks gives all zeros: not
// stopped, not cut off and no pass. The time of a stop has no anchor yet: no check runs the game's code to a stop.
struct PieceLength
{
    friend bool operator==(const PieceLength&, const PieceLength&) = default;

    uint64_t intro = 0;   // to the loop's start, or to the last tick of a piece that stops
    uint64_t pass = 0;    // a pass through the loop, or 0 for a piece that stops
    bool stopped = false; // the piece stops
    bool cut_off = false; // the piece plays on at the cut-off, with no loop found
};

// Walks a piece from the player's start to the end of its first pass through its loop, or to its stop, up to
// `most_samples` of the mixer's samples.
PieceLength MeasurePiece(Player& player, uint64_t most_samples);

} // namespace ntdlib::krawall
