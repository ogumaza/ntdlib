// SPDX-License-Identifier: MIT

// Decoders for the ADPCM formats of Nintendo's consoles: DSP-ADPCM (GameCube, Wii, Wii U, 3DS and Switch), the 3DS's
// IMA-ADPCM, the GameCube's AFC and the GameCube drive's audio streaming format (DTK). Each decoder stops where its
// data ends. A caller that requires every sample checks the length of the result. Four helpers convert between a
// DSP-ADPCM wave's samples and the nibbles and bytes of its frames.

#pragma once

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace ntdlib::wave
{

// The standard IMA-ADPCM tables: the change of the step index for each nibble, and the 89 steps.
inline constexpr std::array<int, 16> kImaIndex = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};
inline constexpr std::array<int, 89> kImaStep = {
    7,    8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,   28,
    31,   34,    37,    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,  118,
    130,  143,   157,   173,   190,   209,   230,   253,   279,   307,   337,   371,   408,   449,  494,
    544,  598,   658,   724,   796,   876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878, 2066,
    2272, 2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845, 8630,
    9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};

// A DSP-ADPCM frame takes 8 bytes: a header byte, then 14 samples of a nibble each. The DSP addresses the samples in
// nibbles, 16 to a frame, with the header in the first two. The four functions below count in T. A 32-bit unsigned
// count wraps as the consoles' 32-bit code does. A signed count divides towards zero.

// The nibble of sample `sample`, from the start of the samples.
template <std::integral T>
constexpr T DspAdpcmNibbleAddress(T sample)
{
    return sample / 14 * 16 + sample % 14 + 2;
}

// The sample at nibble `address`, from the start of the samples. An address on a frame's header gives the frame's first
// sample.
template <std::integral T>
constexpr T DspAdpcmSampleAt(T address)
{
    return address / 16 * 14 + std::max<T>(address % 16, 2) - 2;
}

// The nibbles that the first `samples` samples take, with the headers of their frames. Samples that end a frame take
// none of the next frame's header.
template <std::integral T>
constexpr T DspAdpcmNibbleCount(T samples)
{
    const T rest = samples % 14;

    return samples / 14 * 16 + (rest != 0 ? rest + 2 : 0);
}

// The bytes that the first `samples` samples take: DspAdpcmNibbleCount rounded up to whole bytes. A last odd nibble
// takes its whole byte. DspAdpcmBytes in encode.h counts whole frames instead.
template <std::integral T>
constexpr T DspAdpcmByteCount(T samples)
{
    return (DspAdpcmNibbleCount(samples) + 1) / 2;
}

// How a DSP-ADPCM decoder adds up a sample. The forms give the same results unless the sum passes 32 bits or a frame's
// scale is 2^15. No real wave does either.
enum class DspAdpcmSum
{
    // In 64 bits, then clamped to 16 bits.
    kWide,

    // In 32 bits that wrap, then clamped. AX on the Wii U and the Switch's audio renderer add up this way.
    kWrap,

    // As NW4R SND's decoder on the CPU does. The scale is a 16-bit value: 2^15 becomes -2^15. The sums wrap at 32 bits.
    // The rounding shifts by 10, adds 1 and shifts by 1. It can't wrap.
    kNw4rCpu,

    // As the DSP's accelerator on the GameCube, the Wii and the Wii U does. The prediction's sum, with its rounding,
    // wraps at 32 bits and is shifted. The nibble's term is added after the shift. Only a sum that wraps distinguishes
    // it from kWrap.
    kAccelerator,
};

// The value of a 4-bit two's complement nibble (0 to 15): -8 to 7.
inline int32_t SignedNibble(int32_t nibble)
{
    return nibble >= 8 ? nibble - 16 : nibble;
}

// One DSP-ADPCM sample from a signed nibble (-8 to 7), the frame's scale as a shift (0 to 15), the predictor's
// coefficients and the two samples before it. The function is inline: a renderer's decoder calls it for every sample.
inline int16_t DspAdpcmSample(int32_t nibble, int32_t shift, int32_t c1, int32_t c2, int32_t hist1, int32_t hist2,
                              DspAdpcmSum sum)
{
    switch (sum)
    {
    case DspAdpcmSum::kWide:
        {
            // Use 64 bits: the sum of two coefficient/sample products can overflow 32 bits.
            const int32_t scale = 1 << shift;
            const int64_t v = (int64_t{nibble} * scale << 11) + 1024 + int64_t{c1} * hist1 + int64_t{c2} * hist2;
            return static_cast<int16_t>(std::clamp<int64_t>(v >> 11, -32768, 32767));
        }

    case DspAdpcmSum::kWrap:
        {
            // The sums wrap at 32 bits. A right shift then rounds toward minus infinity.
            const uint32_t scale = uint32_t{1} << shift;
            const uint32_t v = static_cast<uint32_t>(nibble) * 2048 * scale +
                               static_cast<uint32_t>(c1) * static_cast<uint32_t>(hist1) +
                               static_cast<uint32_t>(c2) * static_cast<uint32_t>(hist2) + 1024;
            return static_cast<int16_t>(std::clamp(static_cast<int32_t>(v) >> 11, -32768, 32767));
        }

    case DspAdpcmSum::kNw4rCpu:
        {
            const int32_t scale = static_cast<int16_t>(1 << shift);
            const uint32_t v = static_cast<uint32_t>(c1) * static_cast<uint32_t>(hist1) +
                               static_cast<uint32_t>(c2) * static_cast<uint32_t>(hist2) +
                               static_cast<uint32_t>(scale * nibble * 2048);
            const int32_t rounded = ((static_cast<int32_t>(v) >> 10) + 1) >> 1;
            return static_cast<int16_t>(std::clamp(rounded, -32768, 32767));
        }

    case DspAdpcmSum::kAccelerator:
        {
            const uint32_t prediction = uint32_t{0x400} + static_cast<uint32_t>(c1) * static_cast<uint32_t>(hist1) +
                                        static_cast<uint32_t>(c2) * static_cast<uint32_t>(hist2);
            const int32_t value = nibble * (1 << shift) + (static_cast<int32_t>(prediction) >> 11);
            return static_cast<int16_t>(std::clamp(value, -32768, 32767));
        }
    }

    return 0;
}

// Decodes up to `samples` samples of DSP-ADPCM: 8-byte frames of 14 samples, the high nibble of each byte first.
// `hist1` and `hist2` are the two samples before the first.
std::vector<int16_t> DecodeDspAdpcm(std::span<const uint8_t> data, uint32_t samples, std::span<const int16_t, 16> coefs,
                                    int16_t hist1, int16_t hist2, DspAdpcmSum sum);

// Decodes DSP-ADPCM from sample `start` up to sample `end` of `data` after a jump to `start`, as a decoder does at a
// loop's repeat. The decoder then takes `pred_scale` as the predictor and scale of the frame that contains `start`, and
// `hist1` and `hist2` as the samples before it. Later frames take theirs from their first byte. Stops where `data`
// ends.
std::vector<int16_t> DecodeDspAdpcmFrom(std::span<const uint8_t> data, uint32_t start, uint32_t end,
                                        std::span<const int16_t, 16> coefs, uint8_t pred_scale, int16_t hist1,
                                        int16_t hist2, DspAdpcmSum sum);

// The state at which each repeat of a DSP-ADPCM loop starts: the loop's predictor and scale, and the two samples
// before the loop's start.
struct DspAdpcmLoopState
{
    uint8_t pred_scale = 0;
    int16_t hist1 = 0;
    int16_t hist2 = 0;
};

// Each repeat of the loop of the DSP-ADPCM wave `data` decodes from `state` (DecodeDspAdpcmFrom). `pcm` is the wave's
// first pass. It decodes from the wave's start and ends at the loop's end. Where a repeat differs from the first
// pass, the function appends one repeat to `pcm` and returns the repeat's start: every later repeat then plays the
// same samples, and the loop runs from there to the end of `pcm`. Otherwise it returns `loop_start`.
uint32_t AddDspAdpcmRepeat(std::vector<int16_t>& pcm, std::span<const uint8_t> data, uint32_t loop_start,
                           std::span<const int16_t, 16> coefs, const DspAdpcmLoopState& state, DspAdpcmSum sum);

// Decodes up to `samples` samples of IMA-ADPCM, the low nibble of each byte first, from the sample `sample` and the
// step index `index`. An index past 88 counts as 88.
std::vector<int16_t> DecodeImaAdpcm(std::span<const uint8_t> data, uint32_t samples, int16_t sample, uint8_t index);

// An IMA-ADPCM decoder's state between two samples: the last sample, and the index into the table of steps.
struct ImaAdpcmState
{
    friend bool operator==(const ImaAdpcmState&, const ImaAdpcmState&) = default;

    int16_t sample = 0;
    uint8_t index = 0;
};

// The decoder's state after the nibble `nibble` (0 to 15) from `state`. Its sample is the decoded sample. An index past
// 88 counts as 88. DecodeImaAdpcm decodes each nibble this way.
ImaAdpcmState ImaAdpcmNext(ImaAdpcmState state, uint8_t nibble);

// A decoder's step: the state after a nibble.
using ImaAdpcmStep = ImaAdpcmState (*)(ImaAdpcmState state, uint8_t nibble);

// Decodes up to `samples` samples of the GameCube's 4-bit ADPCM (AFC): 9-byte frames of 16 samples, the high nibble of
// each byte first. `hist1` and `hist2` are the two samples before the first. A frame that the data cuts short isn't
// decoded.
std::vector<int16_t> DecodeAfc(std::span<const uint8_t> data, uint32_t samples, int16_t hist1, int16_t hist2);

// Decodes up to `samples` samples of the GameCube's 2-bit ADPCM: 5-byte frames of 16 samples, four to a byte, the high
// bits of each byte first. The frame's first byte and the prediction are the 4-bit form's. `hist1` and `hist2` are the
// two samples before the first. A frame that the data cuts short isn't decoded.
std::vector<int16_t> DecodeAfc2(std::span<const uint8_t> data, uint32_t samples, int16_t hist1, int16_t hist2);

// DTK ("disc-track ADPCM") is the format that the GameCube's drive streams to the audio interface. A stream is a run of
// stereo frames of 32 bytes, with no header. Byte 0 of a frame gives the right channel's filter (its high nibble) and
// shift (its low nibble). Byte 1 gives the left channel's. Bytes 2 and 3 repeat bytes 0 and 1, and the decoder reads
// only bytes 0 and 1. Bytes 4 to 31 contain 28 samples of each channel in turn: the right one in the low nibble of a
// byte, the left one in its high nibble. The layout and the arithmetic come from vgmstream's decoder of DTK. vgmstream
// names the channels the other way round. The names here follow the console's output in a run of Dolphin: its left
// channel is the one of byte 1 and the high nibbles.
//
// A channel predicts each sample from its last two values. It keeps them at 64 times the scale of its output. Filters
// 0 to 3 weigh them with the coefficients of CD-ROM XA in 64ths: (0, 0), (60, 0), (115, -52) and (98, -55). The
// prediction is rounded, divided by 64 and clamped to 22 bits. Filters 4 to 15 predict 0. The nibble, shifted left by
// 12 and right by the shift, then by 6 to the left, adds to the prediction. That sum is the channel's next value. The
// output is the value divided by 64 and clamped to 16 bits.
inline constexpr std::size_t kDtkFrameBytes = 32;
inline constexpr std::size_t kDtkFrameSamples = 28;

// A DTK channel's decoder state: its last two values, at 64 times the scale of the output.
struct DtkChannelState
{
    friend bool operator==(const DtkChannelState&, const DtkChannelState&) = default;

    int32_t hist1 = 0;
    int32_t hist2 = 0;
};

// The decoder states of a DTK stream's two channels. A stream starts from zeros.
struct DtkState
{
    friend bool operator==(const DtkState&, const DtkState&) = default;

    DtkChannelState left;
    DtkChannelState right;
};

// The samples of one DTK frame, one channel at a time.
struct DtkFrameSamples
{
    std::array<int16_t, kDtkFrameSamples> left{};
    std::array<int16_t, kDtkFrameSamples> right{};
};

// Decodes one DTK frame from `state`, and leaves in `state` the decoder states after the frame.
DtkFrameSamples DecodeDtkFrame(std::span<const uint8_t, kDtkFrameBytes> frame, DtkState& state);

// Decodes every whole frame of the DTK stream `data` from zeros (DecodeDtkFrame): the frames' samples as stereo pairs,
// left first. A last frame that the data cuts short isn't decoded.
std::vector<int16_t> DecodeDtk(std::span<const uint8_t> data);

} // namespace ntdlib::wave
