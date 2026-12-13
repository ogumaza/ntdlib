// SPDX-License-Identifier: MIT

// The shape of a sequence: what a walk through its commands reaches from where it starts, without playing it. The walk
// counts the tracks that the sequence opens and its notes, and finds the aux buses that it sends to. PlaysLikeMusic
// takes a sequence of 3 tracks or more and 50 notes or more for music, whatever its label says.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "ntdlib/commands/sequence.h"

namespace ntdlib::commands
{

// What a walk through a sequence's commands reaches from where the sequence starts: every track that it opens and every
// branch, without playing it.
struct SequenceShape
{
    int tracks = 1; // the track that it starts on, and one for each track that it opens
    int notes = 0;  // note commands, each counted once

    // Whether a command sets the send to aux bus A, B or C to anything but 0: a value, a random value or a variable.
    std::array<bool, 3> aux_sends{};
};

// The fewest tracks and notes of a sequence that PlaysLikeMusic takes for music.
inline constexpr int kMusicMinTracks = 3;
inline constexpr int kMusicMinNotes = 50;

// Whether a sequence of shape `shape` plays like music: it opens at least two tracks besides the one that it starts on
// and has at least 50 notes. The rule finds the music that a label doesn't mark, and the music in archives without
// labels.
inline bool PlaysLikeMusic(const SequenceShape& shape)
{
    return shape.tracks >= kMusicMinTracks && shape.notes >= kMusicMinNotes;
}

// Walks `data`, a sequence's commands, from byte offset `start`: each command once, along every path that a track can
// take. `decode(data, at)` reads the command at byte offset `at`, and gives nothing when it runs past the end of
// `data`. What it gives has a `command` (Command), whose target is a byte offset, and a `size` in bytes, such as
// nwsnd::DecodedCommand. `falls_through(command)` tells whether a track goes on to the next command after `command`.
template <typename Decode, typename FallsThrough>
SequenceShape WalkSequence(std::span<const uint8_t> data, uint32_t start, const Decode& decode,
                           const FallsThrough& falls_through)
{
    SequenceShape shape;
    std::vector<bool> seen(data.size());
    std::vector<std::size_t> todo{start};
    while (!todo.empty())
    {
        std::size_t pc = todo.back();
        todo.pop_back();
        while (pc < data.size() && !seen[pc])
        {
            seen[pc] = true;
            const auto read = decode(data, static_cast<uint32_t>(pc));
            if (!read)
            {
                break;
            }

            const Command& c = read->command;
            shape.notes += c.kind == Kind::kNote ? 1 : 0;
            shape.tracks += c.kind == Kind::kOpenTrack ? 1 : 0;
            if (c.kind == Kind::kSend && c.index < shape.aux_sends.size() &&
                (c.value.source != Source::kValue || c.value.value != 0))
            {
                shape.aux_sends[c.index] = true;
            }

            if (HasTarget(c.kind))
            {
                todo.push_back(c.target);
            }

            if (!falls_through(c))
            {
                break;
            }

            pc += read->size;
        }
    }

    return shape;
}

} // namespace ntdlib::commands
