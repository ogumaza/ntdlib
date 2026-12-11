// SPDX-License-Identifier: MIT

// The GameCube audio interface's stream input and its output with the stream (see audio_interface.h).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "ntdlib/flipper/audio_interface.h"
#include "ntdlib/flipper/game_source.h"
#include "ntdlib/wave/pcm.h"

namespace ntdlib::flipper
{
namespace
{

// The frames of a DMA block.
constexpr std::size_t kBlockFrames = 8;

// The CPU cycle of a count that the counter's clock reaches at `cycle`. The counter counts once the CPU's cycle count
// reaches the clock's.
uint64_t CountCycle(double cycle)
{
    return static_cast<uint64_t>(std::ceil(cycle));
}

// The counter's period in CPU cycles at its 32 kHz or 48 kHz rate.
double CounterPeriod(const AudioInterfaceOptions& options, bool rate_48k)
{
    return rate_48k ? options.clock * options.multiplier_48k / options.divisor_48k
                    : options.clock * options.multiplier_32k / options.divisor_32k;
}

// The periods of `period` cycles in `cycles`, or 0 when they don't fill it exactly.
std::size_t Periods(uint64_t cycles, double period)
{
    const double periods = std::round(static_cast<double>(cycles) / period);

    return periods * period == static_cast<double>(cycles) ? static_cast<std::size_t>(periods) : 0;
}

// `frame` at AIVR's volume `volume`: the low byte scales the left channel and the next byte the right, as
// trunc(sample * volume / 256).
StereoFrame AtVolume(StereoFrame frame, uint32_t volume)
{
    return {static_cast<int16_t>(frame.left * static_cast<int32_t>(volume & 0xff) / 256),
            static_cast<int16_t>(frame.right * static_cast<int32_t>((volume >> 8) & 0xff) / 256)};
}

// The value a third of the way from `a` to `b`.
int16_t Third(int16_t a, int16_t b)
{
    return static_cast<int16_t>((2 * a + b) / 3);
}

// Converts `in`, frames at 32 kHz, to frames at 48 kHz in `out`: three for each two, by linear interpolation one input
// frame late. `last` is the frame before in[0], and becomes in.back(). `out` has 3/2 as many frames as `in`.
void Convert2To3(std::span<const StereoFrame> in, StereoFrame& last, std::span<StereoFrame> out)
{
    for (std::size_t i = 0; i + 1 < in.size(); i += 2)
    {
        const StereoFrame a = in[i];
        const StereoFrame b = in[i + 1];
        const std::size_t at = i / 2 * 3;
        out[at] = last;
        out[at + 1] = {Third(a.left, last.left), Third(a.right, last.right)};
        out[at + 2] = {Third(a.left, b.left), Third(a.right, b.right)};
        last = b;
    }
}

// Puts `in`, frames at the output's rate or at 2/3 of it, in `out` at the output's rate. `last` is the conversion's
// state. Returns false, and leaves `out` as it was, for any other number of frames.
bool ToOutputRate(std::span<const StereoFrame> in, StereoFrame& last, std::span<StereoFrame> out)
{
    if (in.size() == out.size())
    {
        std::copy(in.begin(), in.end(), out.begin());
        return true;
    }

    if (in.size() * 3 == out.size() * 2)
    {
        Convert2To3(in, last, out);
        return true;
    }

    return false;
}

// The sum of two samples, clamped to 16 bits.
int16_t Add(int16_t a, int16_t b)
{
    return wave::ClampToInt16(int32_t{a} + b);
}

} // namespace

void AudioStreamInput::MixBlock(AudioInterface& ai, AudioStreamSource& source, std::span<const uint8_t, 32> block,
                                uint64_t due, uint64_t cycles, std::vector<int16_t>& out)
{
    Advance(ai, source, due);

    // The output: a frame for each period of the 48 kHz counter in the block's time.
    const AudioInterfaceOptions& options = *ai.options_;
    std::vector<StereoFrame> output(Periods(cycles, CounterPeriod(options, true)));

    // The DMA's frames, at 32 kHz or at 48 kHz.
    std::vector<int16_t> samples;
    AppendAudioBlock(samples, block);
    std::array<StereoFrame, kBlockFrames> dma;
    for (std::size_t i = 0; i < dma.size(); i++)
    {
        dma[i] = {samples[2 * i], samples[2 * i + 1]};
    }

    ToOutputRate(dma, last_dma_, output);

    // The stream's frames, at the counter's rate, added to the DMA's.
    const std::size_t slots = Periods(cycles, CounterPeriod(options, (ai.control_ & AudioInterface::kRate48k) != 0));
    const std::vector<StereoFrame> stream = StreamSlots(due, cycles, slots);
    std::vector<StereoFrame> stream_output(output.size());
    if (ToOutputRate(stream, last_stream_, stream_output))
    {
        for (std::size_t i = 0; i < output.size(); i++)
        {
            output[i] = {Add(output[i].left, stream_output[i].left), Add(output[i].right, stream_output[i].right)};
        }
    }

    for (const StereoFrame& frame : output)
    {
        out.push_back(frame.left);
        out.push_back(frame.right);
    }
}

void AudioStreamInput::Advance(AudioInterface& ai, AudioStreamSource& source, uint64_t now)
{
    const uint32_t count = ai.Read(AudioInterface::kSampleCounter, now);
    const uint32_t frames = (count - counted_) & AudioInterface::kCounterMask;

    // Each count takes a frame. The counter's last count came a period before its next one.
    for (uint32_t i = 0; i < frames; i++)
    {
        const uint32_t value = (counted_ + 1 + i) & AudioInterface::kCounterMask;
        if (value == ai.interrupt_timing_ && !(ai.control_ & AudioInterface::kInterruptHold))
        {
            ai.control_ |= AudioInterface::kInterrupt;
        }

        const StereoFrame frame = AtVolume(source.NextStreamFrame(), ai.volume_);
        if (mixing_)
        {
            pending_.push_back({CountCycle(ai.next_count_ - (frames - i) * ai.period_), frame});
        }
    }

    counted_ = count;
}

void AudioStreamInput::Sync(const AudioInterface& ai)
{
    counted_ = ai.samples_;
}

uint64_t AudioStreamInput::NextEvent(const AudioInterface& ai) const
{
    if (!(ai.control_ & AudioInterface::kPlay) || (ai.control_ & AudioInterface::kInterruptHold))
    {
        return UINT64_MAX;
    }

    // The counter reaches AIIT after this many counts. At AIIT already, it reaches it again only after it wraps.
    const uint32_t counts = (ai.interrupt_timing_ - ai.samples_) & AudioInterface::kCounterMask;
    if (counts == 0)
    {
        return UINT64_MAX;
    }

    return CountCycle(ai.next_count_ + (counts - 1) * ai.period_);
}

std::vector<StereoFrame> AudioStreamInput::StreamSlots(uint64_t due, uint64_t cycles, std::size_t slots)
{
    // A frame counted in the block's time falls in the period that ends at or after its count. A frame counted before
    // the block's time falls in the first period. The frames counted after `due` wait for the next block.
    std::vector<StereoFrame> stream(slots);
    const uint64_t start = due - cycles;
    const auto taken =
        std::find_if(pending_.begin(), pending_.end(), [due](const CountedFrame& f) { return f.cycle > due; });
    if (slots != 0)
    {
        const uint64_t period = cycles / slots;
        for (auto f = pending_.begin(); f != taken; ++f)
        {
            const uint64_t slot = f->cycle <= start ? 0 : (f->cycle - start + period - 1) / period - 1;
            stream[std::min<std::size_t>(slot, slots - 1)] = f->frame;
        }
    }

    pending_.erase(pending_.begin(), taken);

    return stream;
}

} // namespace ntdlib::flipper
