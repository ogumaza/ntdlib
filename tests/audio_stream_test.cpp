// SPDX-License-Identifier: MIT

// Tests the GameCube audio interface's stream input (AudioStreamInput) on the interface alone, with a made-up source:
// the frames that the counter takes, the volume, the interrupt at AIIT and AIINTVLD, the resync after a write, and the
// mix of the DMA's block with the stream at 48 kHz, at each rate of the DMA and the stream.

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "xsflib/bytes.h"
#include "xsflib/testing/check.h"

#include "ntdlib/flipper/audio_interface.h"
#include "ntdlib/flipper/dsp_interface.h"

namespace
{

using ntdlib::flipper::AudioInterface;
using ntdlib::flipper::AudioStreamInput;
using ntdlib::flipper::StereoFrame;
using xsflib::testing::Check;

// The GameCube's counter periods and DMA blocks, in CPU cycles.
constexpr uint64_t kPeriod48k = 10'116;
constexpr uint64_t kPeriod32k = 15'174;
constexpr uint64_t kBlock32k = ntdlib::flipper::kGameCubeDspInterface.block_cycles_32k;
constexpr uint64_t kBlock48k = ntdlib::flipper::kGameCubeDspInterface.block_cycles_48k;

// AICR's bits.
constexpr uint32_t kPlay = 1u << 0;
constexpr uint32_t kRate48k = 1u << 1;
constexpr uint32_t kInterruptMask = 1u << 2;
constexpr uint32_t kInterrupt = 1u << 3;
constexpr uint32_t kInterruptHold = 1u << 4;
constexpr uint32_t kResetCounter = 1u << 5;
constexpr uint32_t kDmaRate32k = 1u << 6;

// A source whose frame n is (n + 1, -(n + 1)) times `scale`, counting the frames it gives.
class RampSource final : public ntdlib::flipper::AudioStreamSource
{
public:
    explicit RampSource(int scale = 1) : scale_(scale)
    {
    }

    StereoFrame NextStreamFrame() override
    {
        const int value = (++taken) * scale_;

        return {static_cast<int16_t>(value), static_cast<int16_t>(-value)};
    }

    int taken = 0;

private:
    int scale_;
};

// An interface with its stream input, and the writes a machine makes: Advance before each register access, Sync after
// each write.
struct Interface
{
    void Write(uint32_t offset, uint32_t value, uint64_t now)
    {
        stream.Advance(ai, source, now);
        ai.Write(offset, value, now);
        stream.Sync(ai);
    }

    uint32_t Read(uint32_t offset, uint64_t now)
    {
        stream.Advance(ai, source, now);

        return ai.Read(offset, now);
    }

    AudioInterface ai{ntdlib::flipper::kGameCubeAudioInterface};
    AudioStreamInput stream;
    RampSource source;
};

// A DMA block whose frame i is (left_i, right_i), big-endian, right first.
std::array<uint8_t, 32> Block(const std::array<int16_t, 8>& left, const std::array<int16_t, 8>& right)
{
    std::array<uint8_t, 32> block{};
    for (std::size_t i = 0; i < 8; i++)
    {
        xsflib::StoreBe16(&block[i * 4], static_cast<uint16_t>(right[i]));
        xsflib::StoreBe16(&block[i * 4 + 2], static_cast<uint16_t>(left[i]));
    }

    return block;
}

// Frame i of `out`, left first.
StereoFrame FrameAt(const std::vector<int16_t>& out, std::size_t i)
{
    return {out[2 * i], out[2 * i + 1]};
}

// Each count takes a frame from the source at AIVR's volume: trunc(sample * volume / 256), the low byte on the left.
void CheckCounts()
{
    Interface in;
    in.stream.SetMixing(true);
    in.Write(0x04, 0x46ff, 0);
    in.Write(0x00, kPlay | kRate48k, 1000);
    in.Read(0x08, 1000 + 3 * kPeriod48k - 1);
    Check(in.source.taken == 2, "counts: two frames before the third count");
    in.Read(0x08, 1000 + 3 * kPeriod48k);
    Check(in.source.taken == 3, "counts: a frame at each count");

    Interface loud;
    loud.source = RampSource(1000);
    loud.stream.SetMixing(true);
    loud.Write(0x04, 0x46ff, 0);
    loud.Write(0x00, kPlay | kRate48k | kDmaRate32k, 0);
    std::vector<int16_t> out;
    const std::array<uint8_t, 32> silence{};
    loud.stream.MixBlock(loud.ai, loud.source, silence, kBlock32k, kBlock32k, out);
    Check(out.size() == 24, "counts: a block at 32 kHz gives 12 frames at 48 kHz");
    Check(
        FrameAt(out, 0) == StereoFrame{static_cast<int16_t>(1000 * 255 / 256), static_cast<int16_t>(-1000 * 70 / 256)},
        "counts: the volume truncates toward zero, the low byte on the left");
    Check(FrameAt(out, 11) ==
              StereoFrame{static_cast<int16_t>(12000 * 255 / 256), static_cast<int16_t>(-12000 * 70 / 256)},
          "counts: the block's last frame is its 12th count");
}

// The counter raises AIINT at AIIT, whatever AIINTMSK says. AIINTMSK lets it reach the processor interface. AIINTVLD
// keeps AIINT as it is. A write of 1 to AIINT clears it.
void CheckInterrupt()
{
    Interface in;
    in.Write(0x0c, 5, 0);
    in.Write(0x00, kPlay | kRate48k, 1000);
    Check(in.stream.NextEvent(in.ai) == 1000 + 5 * kPeriod48k, "interrupt: the event is the fifth count");
    in.Read(0x08, 1000 + 5 * kPeriod48k - 1);
    Check(!(in.ai.Read(0x00, 0) & kInterrupt), "interrupt: not before AIIT");
    in.Read(0x08, 1000 + 5 * kPeriod48k);
    Check((in.ai.Read(0x00, 0) & kInterrupt) && !in.ai.InterruptPending(), "interrupt: AIINT at AIIT, masked");
    Check(in.stream.NextEvent(in.ai) == UINT64_MAX, "interrupt: no event while the counter is at AIIT");

    in.Write(0x00, kPlay | kRate48k | kInterruptMask, 1000 + 5 * kPeriod48k);
    Check(in.ai.InterruptPending(), "interrupt: AIINTMSK lets AIINT through");
    in.Write(0x00, kPlay | kRate48k | kInterruptMask | kInterrupt, 1000 + 5 * kPeriod48k);
    Check(!in.ai.InterruptPending(), "interrupt: a write of 1 clears AIINT");

    in.Write(0x0c, 8, 1000 + 5 * kPeriod48k);
    in.Write(0x00, kPlay | kRate48k | kInterruptMask | kInterruptHold, 1000 + 5 * kPeriod48k);
    Check(in.stream.NextEvent(in.ai) == UINT64_MAX, "interrupt: no event under AIINTVLD");
    in.Read(0x08, 1000 + 9 * kPeriod48k);
    Check(!in.ai.InterruptPending(), "interrupt: AIINTVLD keeps AIINT clear");
}

// SCRESET resets the counter, and the stream counts on from 0 without taking frames for the reset.
void CheckReset()
{
    Interface in;
    in.Write(0x00, kPlay | kRate48k, 0);
    in.Read(0x08, 10 * kPeriod48k);
    in.Write(0x00, kPlay | kRate48k | kResetCounter, 10 * kPeriod48k);
    Check(in.source.taken == 10 && in.ai.Read(0x08, 10 * kPeriod48k) == 0, "reset: the counter is 0");
    in.Read(0x08, 12 * kPeriod48k);
    Check(in.source.taken == 12, "reset: two more frames");
}

// The mix at a DMA of 32 kHz: the DMA's frames go to 48 kHz by linear interpolation one frame late, and a stream at
// 48 kHz adds one frame to each output frame.
void CheckMix32k()
{
    Interface in;
    in.stream.SetMixing(true);
    in.Write(0x04, 0xffff, 0);
    in.Write(0x00, kPlay | kRate48k | kDmaRate32k, 0);
    std::vector<int16_t> out;
    const auto block = Block({300, 600, 900, 1200, 1500, 1800, 2100, 2400}, {-300, 0, 300, 600, 900, 1200, 1500, 1800});
    in.stream.MixBlock(in.ai, in.source, block, kBlock32k, kBlock32k, out);

    // Output frame k sits at input frame 2k/3 - 1. Frame 0 is the frame before the block (silence), frame 1 is 2/3 of
    // the way to the block's first frame, frame 2 a third of the way from its first to its second, frame 3 its second.
    const auto stream = [](int n)
    {
        return StereoFrame{static_cast<int16_t>(n * 255 / 256), static_cast<int16_t>(-n * 255 / 256)};
    };

    Check(FrameAt(out, 0) == stream(1), "mix 32k: frame 0 is the frame before the block");
    Check(FrameAt(out, 1) ==
              StereoFrame{static_cast<int16_t>(200 + stream(2).left), static_cast<int16_t>(-200 + stream(2).right)},
          "mix 32k: frame 1, two thirds of the way to the first frame");
    Check(FrameAt(out, 2) ==
              StereoFrame{static_cast<int16_t>(400 + stream(3).left), static_cast<int16_t>(-200 + stream(3).right)},
          "mix 32k: frame 2, a third of the way to the second frame");
    Check(FrameAt(out, 3) ==
              StereoFrame{static_cast<int16_t>(600 + stream(4).left), static_cast<int16_t>(0 + stream(4).right)},
          "mix 32k: frame 3 is the second frame");

    out.clear();
    in.stream.MixBlock(in.ai, in.source, block, 2 * kBlock32k, kBlock32k, out);
    Check(FrameAt(out, 0) ==
              StereoFrame{static_cast<int16_t>(2400 + stream(13).left), static_cast<int16_t>(1800 + stream(13).right)},
          "mix 32k: the next block starts with the last block's last frame");
}

// The mix at a DMA of 48 kHz takes the DMA's frames one for one. A stream that starts in a block's time fills the
// block's last periods, and one at 32 kHz is dropped while the DMA runs at 48 kHz.
void CheckMix48k()
{
    Interface in;
    in.source = RampSource(256);
    in.stream.SetMixing(true);
    in.Write(0x04, 0xffff, 0);
    in.Write(0x00, kRate48k, 0);
    in.Write(0x00, kPlay | kRate48k, kBlock48k - 3 * kPeriod48k);
    std::vector<int16_t> out;
    const auto block = Block({1, 2, 3, 4, 5, 6, 7, 8}, {8, 7, 6, 5, 4, 3, 2, 1});
    in.stream.MixBlock(in.ai, in.source, block, kBlock48k, kBlock48k, out);
    Check(out.size() == 16 && FrameAt(out, 0) == StereoFrame{1, 8} && FrameAt(out, 4) == StereoFrame{5, 4},
          "mix 48k: the DMA's frames one for one, and silence before the stream");
    Check(in.source.taken == 3 && FrameAt(out, 5) == StereoFrame{6 + 255, 3 - 255},
          "mix 48k: the stream's first frame falls in the period of its count");
    Check(FrameAt(out, 6) == StereoFrame{7 + 510, 2 - 510} && FrameAt(out, 7) == StereoFrame{8 + 765, 1 - 765},
          "mix 48k: the stream's frames fill the block's last periods");

    Interface slow;
    slow.stream.SetMixing(true);
    slow.Write(0x04, 0xffff, 0);
    slow.Write(0x00, kPlay, 0);
    out.clear();
    slow.stream.MixBlock(slow.ai, slow.source, block, kBlock48k, kBlock48k, out);
    Check(slow.source.taken == 5 && FrameAt(out, 7) == StereoFrame{8, 1}, "mix 48k: a stream at 32 kHz is dropped");
}

// A stream at 32 kHz with a DMA at 32 kHz goes to 48 kHz like the DMA's frames. Without mixing, the frames are taken
// and dropped.
void CheckStream32k()
{
    Interface in;
    in.source = RampSource(256);
    in.stream.SetMixing(true);
    in.Write(0x04, 0xffff, 0);
    in.Write(0x00, kPlay | kDmaRate32k, 0);
    std::vector<int16_t> out;
    const std::array<uint8_t, 32> silence{};
    in.stream.MixBlock(in.ai, in.source, silence, kBlock32k, kBlock32k, out);
    Check(in.source.taken == 8 && out.size() == 24 && FrameAt(out, 1) == StereoFrame{170, -170} &&
              FrameAt(out, 2) == StereoFrame{340, -340} && FrameAt(out, 3) == StereoFrame{510, -510},
          "stream 32k: the stream goes to 48 kHz too");
    Check(kBlock32k == 8 * kPeriod32k, "stream 32k: a block lasts 8 counts at 32 kHz");

    Interface dropped;
    dropped.Write(0x00, kPlay | kRate48k, 0);
    dropped.Read(0x08, 100 * kPeriod48k);
    out.clear();
    dropped.stream.MixBlock(dropped.ai, dropped.source, silence, 100 * kPeriod48k, kBlock32k, out);
    Check(dropped.source.taken == 100 && FrameAt(out, 11) == StereoFrame{}, "stream: without mixing, no stream");
}

} // namespace

int main()
{
    CheckCounts();
    CheckInterrupt();
    CheckReset();
    CheckMix32k();
    CheckMix48k();
    CheckStream32k();

    return xsflib::testing::Summary("audio_stream");
}
