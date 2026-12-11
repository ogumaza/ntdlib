// SPDX-License-Identifier: MIT

// The audio interface's registers (physical 0x0C006C00): the control register (AICR), the volume, the sample counter
// and its interrupt timing. The counter counts the samples that the interface streams from the disc. The OS reads it to
// time audio. The DMA that feeds the interface from main memory belongs to the DSP interface.
//
// AudioStreamInput adds the GameCube's stream input: the samples of the disc drive's audio streaming, taken one each
// time the counter counts, at the volume of AIVR, the interrupt at AIIT, and the mix of the stream with the DMA's
// output at 48 kHz. Its code is in a source file of its own. A machine without the stream, such as the Wii's, then
// links none of it.

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace ntdlib::flipper
{

// What differs between the GameCube's and the Wii's audio interfaces: the sample counter's rates. The counter counts
// once every clock * multiplier / divisor CPU cycles, at 32 kHz (AISFR clear) or at 48 kHz (AISFR set).
struct AudioInterfaceOptions
{
    double clock; // the CPU's clock in Hz
    double multiplier_32k;
    double divisor_32k;
    double multiplier_48k;
    double divisor_48k;
};

// The options for each console. The GameCube's rates are 108 MHz / 3,372 and 108 MHz / 2,248.
inline constexpr AudioInterfaceOptions kGameCubeAudioInterface{486'000'000.0, 3'372.0, 108'000'000.0, 2'248.0,
                                                               108'000'000.0};
inline constexpr AudioInterfaceOptions kWiiAudioInterface{729'000'000.0, 1.0, 32'000.0, 1.0, 48'000.0};

// The rate at which the GameCube's audio interface plays the DSP's output in its 32 kHz mode: 108 MHz / 3,372, about
// 32,028.47 Hz. A driver's code may use a value of its own, such as JAudio's 32,028.5 (jaudio::kGameDspRate).
inline constexpr double kDspOutputRate = kGameCubeAudioInterface.divisor_32k / kGameCubeAudioInterface.multiplier_32k;

class AudioStreamInput;

// A value type. A machine keeps it with its other registers and copies it in its snapshots.
class AudioInterface
{
public:
    // The interface stores a pointer to `options`. They have to outlive the interface.
    explicit AudioInterface(const AudioInterfaceOptions& options) : options_(&options)
    {
    }

    // The 32-bit register at `offset`, at CPU cycle `now`.
    uint32_t Read(uint32_t offset, uint64_t now);

    // Writes the 32-bit register at `offset` at CPU cycle `now`. A write to AICR returns the DMA rate that its AIDFR
    // bit selects: true for 32 kHz. The machine passes it to the DSP interface.
    std::optional<bool> Write(uint32_t offset, uint32_t value, uint64_t now);

    // Whether the interface's interrupt is pending and enabled (AIINT and AIINTMSK): the AI line to the processor
    // interface. Only AudioStreamInput raises AIINT.
    bool InterruptPending() const
    {
        return (control_ & kInterrupt) && (control_ & kInterruptMask);
    }

private:
    friend class AudioStreamInput;

    // AICR's bits: PSTAT (0) runs the sample counter. AISFR (1) selects its rate (48 kHz when set). AIINTMSK (2)
    // enables the interrupt. AIINT (3) is the interrupt's flag, and clears when written with 1. AIINTVLD (4), when set,
    // keeps AIINT as it is when the counter reaches AIIT. SCRESET (5) resets the counter and reads back 0. AIDFR (6)
    // selects the DMA's rate (32 kHz when set).
    static constexpr uint32_t kPlay = 1u << 0;
    static constexpr uint32_t kRate48k = 1u << 1;
    static constexpr uint32_t kInterruptMask = 1u << 2;
    static constexpr uint32_t kInterrupt = 1u << 3;
    static constexpr uint32_t kInterruptHold = 1u << 4;
    static constexpr uint32_t kResetCounter = 1u << 5;
    static constexpr uint32_t kDmaRate32k = 1u << 6;

    // The registers' offsets from 0x0C006C00.
    static constexpr uint32_t kControlRegister = 0x00;
    static constexpr uint32_t kVolumeRegister = 0x04;
    static constexpr uint32_t kSampleCounter = 0x08;
    static constexpr uint32_t kInterruptTiming = 0x0c;

    // The counter's 31 bits.
    static constexpr uint32_t kCounterMask = 0x7fffffff;

    // Counts the samples up to `now`.
    void AdvanceSampleCounter(uint64_t now);

    const AudioInterfaceOptions* options_;
    uint32_t control_ = 0;
    uint32_t volume_ = 0;
    uint32_t interrupt_timing_ = 0;
    uint32_t samples_ = 0;
    double next_count_ = 0.0; // the CPU cycle of the counter's next count
    double period_ = 0.0;     // and the cycles between counts
};

// A stereo frame of 16-bit samples.
struct StereoFrame
{
    friend bool operator==(const StereoFrame&, const StereoFrame&) = default;

    int16_t left = 0;
    int16_t right = 0;
};

// The source of the GameCube audio interface's stream input: the disc drive's audio streaming. The interface takes one
// frame each time its sample counter counts.
class AudioStreamSource
{
public:
    // The stream's next frame, or zeros while the drive streams nothing.
    virtual StereoFrame NextStreamFrame() = 0;

protected:
    ~AudioStreamSource() = default;
};

// The GameCube audio interface's stream input and its output with the stream. A value type that a machine keeps with
// its AudioInterface and copies in its snapshots. The machine passes the interface and the source to each call.
//
// The machine calls Advance before each access to the interface's registers and before each event of the source, such
// as the end of a drive command, and Sync after each write to the interface's registers. Each count of the sample
// counter then takes the source's next frame, in time order. YAGCD documents the registers. The volume law,
// trunc(sample * volume / 256) with AIVR's low byte on the left, is the one that Dolphin's output shows as a black box.
//
// MixBlock makes the output at the 48 kHz rate (108 MHz / 2,248). The DMA's output at 32 kHz and a stream at 32 kHz go
// to 48 kHz two frames to three, by linear interpolation that runs one input frame late. No source documents how the
// hardware converts. The two inputs add, and the sum saturates at 16 bits.
class AudioStreamInput
{
public:
    // The output's frames: the DMA's block, due at CPU cycle `due` and lasting `cycles`, mixed with the stream's frames
    // that the counter counted in that time. `block` is 8 stereo frames, big-endian, right first, at AIDFR's rate. The
    // output covers the same time at 48 kHz, left first, and goes to the end of `out`. A stream at 32 kHz is mixed only
    // when the DMA runs at 32 kHz too. Otherwise its frames are dropped.
    void MixBlock(AudioInterface& ai, AudioStreamSource& source, std::span<const uint8_t, 32> block, uint64_t due,
                  uint64_t cycles, std::vector<int16_t>& out);

    // Takes the frames that the counter counts up to `now` from `source`, and raises AIINT when the counter reaches
    // AIIT unless AIINTVLD is set.
    void Advance(AudioInterface& ai, AudioStreamSource& source, uint64_t now);

    // Counts on from the counter's value after a write to the interface's registers.
    void Sync(const AudioInterface& ai);

    // The CPU cycle at which the counter reaches AIIT, or UINT64_MAX while it doesn't count or AIINTVLD is set.
    uint64_t NextEvent(const AudioInterface& ai) const;

    // Whether Advance keeps the stream's frames for MixBlock. A machine that doesn't mix the stream leaves it off: its
    // frames are taken from the source and dropped.
    void SetMixing(bool mixing)
    {
        mixing_ = mixing;
    }

private:
    // A frame of the stream at the volume of AIVR, and the CPU cycle of its count.
    struct CountedFrame
    {
        uint64_t cycle = 0;
        StereoFrame frame;
    };

    // The stream's frames counted in the block's time, one for each of `slots` periods. A period without a frame stays
    // silent.
    std::vector<StereoFrame> StreamSlots(uint64_t due, uint64_t cycles, std::size_t slots);

    uint32_t counted_ = 0; // the counter's value at the last frame taken
    bool mixing_ = false;
    std::vector<CountedFrame> pending_;
    StereoFrame last_dma_;    // the last frame of the DMA's output at 32 kHz, for its conversion to 48 kHz
    StereoFrame last_stream_; // and of the stream's at 32 kHz
};

} // namespace ntdlib::flipper
