// SPDX-License-Identifier: MIT

// The echo that a game sets up in the FX lines of JAudio's DSP program: the lines that a note's effect send reaches,
// their reverb time, and the echo that lengthens a sequence.

#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>

#include "ntdlib/jaudio/fx_lines.h"
#include "ntdlib/jaudio/mix_configs.h"
#include "ntdlib/sequence_export/jaudio/envelope.h"

namespace ntdlib::sequence_export::jaudio
{

// The FX lines that a game sets up (JASDsp::setFXLine), in the order of the lines. A line that the game leaves alone is
// off.
struct GameFxLines
{
    ntdlib::jaudio::FxLines lines{};
    double rate = kGameDspRate; // of the game's mix, in Hz

    bool operator==(const GameFxLines&) const = default;
};

// A game's echo, as the performer plays it to find where a sequence ends: FX lines 0 and 1 as the left and the right
// line. A line delays the voices' effect sends and passes them through a filter. The filter's output feeds back into
// the line and goes to the mix.
struct EchoLine
{
    uint32_t delay = 0;       // in sub-frames
    float feedback = 0.0f;    // the filter's gain
    float volume = 0.0f;      // the output's level in the mix
    float voice_level = 0.0f; // the game's output of a voice at a volume of 1, as a share of the voice's samples
};

// Returns the echo of `fx`, whose lines 0 and 1 have one delay and one filter. A line's filter counts as one gain: its
// largest gain over the frequencies. The volume is the most that a side gets of the lines' levels. A line that goes to
// the left bus of the surround reaches both sides through the surround matrix. No frequency of the game's echo then
// falls silent later than the performer's echo, unless the lines feed each other. The echo leaves that feed out.
EchoLine EchoLineOf(const GameFxLines& fx, float voice_level);

// The level at which a note's effect send reaches each FX line.
using FxSends = std::array<float, ntdlib::jaudio::kFxLines>;

// Returns the sends of a voice at the centre, with a full effect send and no surround, whose mixers are `configs`. The
// auto mixer sends to lines 2 and 3.
FxSends FxSendsOf(const ntdlib::jaudio::MixConfigs& configs);

// Returns the FX lines that `sends` reach, for the approximations, such as "FX lines 0 and 1".
std::string FxSendsName(const FxSends& sends);

// What a game's FX lines play to the stereo output of one set of sends.
struct FxResponse
{
    bool silent = false;        // the output is silent: the lines are off, or reach no output
    std::optional<double> time; // the reverb time in seconds, if the output gives one
};

// The responses of a game's FX lines. Each comes from a run of the DSP program's model with one impulse, once.
class FxResponses
{
public:
    explicit FxResponses(const GameFxLines& fx) : fx_(fx)
    {
    }

    FxResponse Of(const FxSends& sends);

private:
    GameFxLines fx_;
    std::mutex mutex_;
    std::map<FxSends, FxResponse> responses_;
};

} // namespace ntdlib::sequence_export::jaudio
