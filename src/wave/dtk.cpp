// SPDX-License-Identifier: MIT

// The decoder of DTK, the GameCube drive's audio streaming format. adpcm.h gives the layout of a frame and the
// arithmetic. The decoder has a source file of its own. A program that decodes only the other formats then links none
// of it.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "ntdlib/wave/adpcm.h"
#include "ntdlib/wave/pcm.h"

namespace ntdlib::wave
{
namespace
{

// The coefficients of each filter, in 64ths, for the last value and the one before it. Filters 4 to 15 predict 0.
struct DtkFilter
{
    int32_t c1 = 0;
    int32_t c2 = 0;
};

constexpr std::array<DtkFilter, 4> kDtkFilters = {{{0, 0}, {60, 0}, {115, -52}, {98, -55}}};

// The limits of a prediction: 22 bits.
constexpr int32_t kDtkPredictionMin = -(1 << 21);
constexpr int32_t kDtkPredictionMax = (1 << 21) - 1;

// The frame's bytes of each channel's filter and shift, and the first byte of its samples.
constexpr std::size_t kDtkRightHeader = 0;
constexpr std::size_t kDtkLeftHeader = 1;
constexpr std::size_t kDtkSamples = 4;

// Decodes one channel of a frame: `header` gives the filter and the shift, and `nibble(i)` the signed nibble of sample
// `i`. Leaves in `state` the channel's state after the frame.
template <typename Nibble>
std::array<int16_t, kDtkFrameSamples> DecodeDtkChannel(uint8_t header, DtkChannelState& state, Nibble nibble)
{
    const std::size_t filter = header >> 4;
    const int32_t shift = header & 0x0f;
    const DtkFilter coefs = filter < kDtkFilters.size() ? kDtkFilters[filter] : DtkFilter{};

    std::array<int16_t, kDtkFrameSamples> out{};
    for (std::size_t i = 0; i < kDtkFrameSamples; i++)
    {
        const int32_t prediction = std::clamp((state.hist1 * coefs.c1 + state.hist2 * coefs.c2 + 32) >> 6,
                                              kDtkPredictionMin, kDtkPredictionMax);
        const int32_t value = (nibble(i) * (1 << 12) >> shift) * (1 << 6) + prediction;
        state.hist2 = state.hist1;
        state.hist1 = value;
        out[i] = ClampToInt16(value >> 6);
    }

    return out;
}

} // namespace

DtkFrameSamples DecodeDtkFrame(std::span<const uint8_t, kDtkFrameBytes> frame, DtkState& state)
{
    const std::span<const uint8_t> samples = frame.subspan(kDtkSamples);
    const auto low = [samples](std::size_t i)
    {
        return SignedNibble(samples[i] & 0x0f);
    };
    const auto high = [samples](std::size_t i)
    {
        return SignedNibble(samples[i] >> 4);
    };

    DtkFrameSamples out;
    out.left = DecodeDtkChannel(frame[kDtkLeftHeader], state.left, high);
    out.right = DecodeDtkChannel(frame[kDtkRightHeader], state.right, low);

    return out;
}

std::vector<int16_t> DecodeDtk(std::span<const uint8_t> data)
{
    const std::size_t frames = data.size() / kDtkFrameBytes;
    std::vector<int16_t> out;
    out.reserve(frames * kDtkFrameSamples * 2);
    DtkState state;
    for (std::size_t f = 0; f < frames; f++)
    {
        const DtkFrameSamples samples = DecodeDtkFrame(data.subspan(f * kDtkFrameBytes).first<kDtkFrameBytes>(), state);
        for (std::size_t i = 0; i < kDtkFrameSamples; i++)
        {
            out.push_back(samples.left[i]);
            out.push_back(samples.right[i]);
        }
    }

    return out;
}

} // namespace ntdlib::wave
