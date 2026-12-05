// SPDX-License-Identifier: MIT

// The SoundFont of the game's samples that a Krawall module's notes play.

#pragma once

#include <compare>
#include <cstdint>
#include <vector>

#include "seqlib/sf2/soundfont.h"
#include "xsflib/mapped_bytes.h"

#include "ntdlib/krawall/module.h"
#include "ntdlib/sequence_export/steps/module_instruments.h"

namespace ntdlib::sequence_export::krawall
{

// The note that the player plays a sample at its rate on, C-4, and the MIDI key that the SoundFont gives it.
constexpr uint32_t kRootNote = 48;
constexpr int kRootKey = 60;

// Each instrument is a game sample played from a given offset. Instruments become SoundFont presets, numbered in order
// of first use. A shared SoundFont can use one set for all the game's modules.
class InstrumentSet
{
public:
    // Returns the program of sample `sample`, number `index` in the game's table, played from point `offset`, adding it
    // if it's new. Programs from 128 on go in the banks after the first.
    int Program(uint32_t sample, int index, uint32_t offset);

    // Returns the number in the game's table of each program's sample, in the programs' order.
    std::vector<int> Samples() const;

    // Returns the SoundFont of the instruments, with the samples from `image`, the bytes that the player reads.
    seqlib::sf2::SoundFont Build(xsflib::MappedBytes image, const ntdlib::krawall::PlayerInfo& info) const;

private:
    // A sample played from a point: the address of its header, and the point.
    struct Played
    {
        auto operator<=>(const Played&) const = default;

        uint32_t sample = 0;
        uint32_t offset = 0;
    };

    ntdlib::sequence_export::steps::ModuleInstruments<Played> instruments_{3};
};

// Returns the rate in Hz at which the hardware plays a sample's C-4: the player's rate at kLibraryMixRate, times the
// mix rate of `info` over it, to the nearest Hz. The SoundFont sample gets that rate, on key 60, and each note's key
// comes from it.
uint32_t SampleRate(xsflib::MappedBytes image, const ntdlib::krawall::PlayerInfo& info, uint32_t sample);

} // namespace ntdlib::sequence_export::krawall
