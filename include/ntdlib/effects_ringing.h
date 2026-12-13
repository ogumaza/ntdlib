// SPDX-License-Identifier: MIT

// How long a console's aux effects ring after the sound that reaches them stops: a reverb or a delay goes on making
// sound from what it was sent. RingCounter counts the frames since the last frame with sound. The effects ring for a
// second of frames after it, and for the longest delay of a bus on top of that.

#pragma once

#include <cstdint>
#include <limits>

namespace ntdlib
{

// The frames since the last frame with sound, for the length of the ring of the aux effects. The caller tells each
// frame whether it had sound (Update): its output was audible, or also a channel played and could send to the
// effects, as the caller's console counts it.
class RingCounter
{
public:
    // The count before the first frame with sound. The effects don't ring then.
    static constexpr uint64_t kNeverSounded = std::numeric_limits<uint64_t>::max();

    // A counter for a console with `second_frames` frames in a second.
    explicit constexpr RingCounter(uint64_t second_frames) : second_frames_(second_frames)
    {
    }

    // Counts a frame. A frame with sound starts the count again.
    constexpr void Update(bool sounding)
    {
        if (sounding)
        {
            quiet_frames_ = 0;
        }
        else if (quiet_frames_ != kNeverSounded)
        {
            ++quiet_frames_;
        }
    }

    // Whether the effects still ring: fewer frames since the last frame with sound than a second and `delay_frames`,
    // the longest delay of a bus in frames. False before the first frame with sound.
    constexpr bool Ringing(uint64_t delay_frames = 0) const
    {
        return quiet_frames_ != kNeverSounded && quiet_frames_ < second_frames_ + delay_frames;
    }

    // The frames since the last frame with sound, or kNeverSounded, for a snapshot of the caller.
    constexpr uint64_t QuietFrames() const
    {
        return quiet_frames_;
    }

    // Takes the count of a snapshot (QuietFrames).
    constexpr void Restore(uint64_t quiet_frames)
    {
        quiet_frames_ = quiet_frames;
    }

private:
    uint64_t second_frames_;
    uint64_t quiet_frames_ = kNeverSounded;
};

} // namespace ntdlib
