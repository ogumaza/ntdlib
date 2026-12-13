// SPDX-License-Identifier: MIT

// Pikmin 2's conductors (see performer.h): the side of the performer's tracks in the calls to the conductor
// (ntdlib/jaudio/conductor.h), and the first track's beat. PSGame::seqCpuSync (0x803372e0 in the USA release's
// main.dol) passes 0x2e00 to the first track's beat (0x8033d374).

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>

#include "ntdlib/jaudio/calc.h"
#include "ntdlib/jaudio/conductor.h"
#include "sequence_export/jaudio/performer.h"

namespace ntdlib::sequence_export::jaudio
{

// The conductor's track of a performer's track is its slot among its parent's children. Its module is the module that
// its last call 0x800 started, as the game keeps it in the track's registers 20 and 21 (PSSystem::setObject).
class Performer::ConductorTrackHost final : public ntdlib::jaudio::ConductorHost
{
public:
    ConductorTrackHost(Performer& performer, int t) : performer_(performer), t_(t)
    {
    }

    uint16_t Data16(uint32_t offset) const override
    {
        return static_cast<uint16_t>(performer_.Data16(offset));
    }

    uint32_t Data24(uint32_t offset) const override
    {
        return performer_.Data24(offset);
    }

    uint16_t ReadPort(uint32_t port) const override
    {
        return performer_.TrackAt(t_).ports[port];
    }

    void WritePort(uint32_t port, uint16_t value) override
    {
        performer_.WritePortApp(t_, port, value);
    }

    int TrackNumber() const override
    {
        return performer_.ChildNumber(t_);
    }

    std::optional<ntdlib::jaudio::ConductorModuleRef> Module() const override
    {
        const int number = performer_.TrackAt(t_).conductor_track;
        if (number < 0)
        {
            return std::nullopt;
        }

        return ntdlib::jaudio::ConductorModuleRef{static_cast<uint32_t>(number),
                                                  performer_.TrackAt(t_).conductor_module};
    }

    void SetTempo(uint8_t tempo) override
    {
        Track& tr = performer_.TrackAt(t_);
        tr.tempo = tempo;
        if (tr.parent < 0)
        {
            performer_.tempo_ = tempo;
            tr.dirty = true;
            performer_.EmitTempo();
        }
    }

    void StartModule(const ntdlib::jaudio::ConductorModuleRef& ref,
                     const ntdlib::jaudio::ConductorModule& module) override
    {
        Track& tr = performer_.TrackAt(t_);
        tr.conductor_track = static_cast<int>(ref.track);
        tr.conductor_module = ref.module;
        performer_.SetParam(t_, 0, ntdlib::jaudio::ConductorLevel(module.volume), 0);
        performer_.SetParam(t_, 3, ntdlib::jaudio::ConductorLevel(module.pan), 0);
        tr.transpose = static_cast<int8_t>(module.transpose);
    }

    uint32_t Draw(uint32_t n) override
    {
        return performer_.ConductorRandom(n);
    }

private:
    Performer& performer_;
    int t_;
};

int Performer::ChildNumber(int t) const
{
    const Track& tr = TrackAt(t);
    if (tr.parent < 0)
    {
        return -1;
    }
    const std::array<int, kChildren>& siblings = TrackAt(tr.parent).children;
    const auto it = std::ranges::find(siblings, t);
    return it != siblings.end() ? static_cast<int>(it - siblings.begin()) : -1;
}

uint32_t Performer::ConductorRandom(uint32_t n)
{
    // PSSystem::oRandom steps as a linear congruential generator. Its top 23 bits make a float in [0, 1), and the
    // product with n, in single precision, gives the draw (0x8033b13c).
    last_draw_ = tick_;
    conductor_random_ = ntdlib::jaudio::NextFastRandom(conductor_random_);
    const float unit = ntdlib::jaudio::FastRandomUnit(conductor_random_);
    return static_cast<uint32_t>(static_cast<float>(n) * unit);
}

std::optional<uint16_t> Performer::ConductorCall(int t, uint16_t id)
{
    switch (id)
    {
    case 0x2e00:
        return ConductorBeat();

    case 0xe00:
        // SeqTrackRoot::init (0x803426b0) clears the beat.
        if (TrackAt(t).parent < 0)
        {
            beat_top_ = false;
        }
        return std::nullopt;

    default:
        if (id >= 0x900 && id <= 0xd00 && ntdlib::jaudio::Conductor::TakesRequest(id) &&
            TrackAt(t).conductor_track >= 0)
        {
            // The calls to a module move the conductor on. A pass that only rests still changes what the track plays
            // next.
            Changed(t);
        }
        ConductorTrackHost host(*this, t);
        return conductor_->Request(host, id);
    }
}

uint16_t Performer::ConductorBeat()
{
    // AutoBgmSeqTrackRoot::beatUpdate (0x8033d374): every other call is a beat, and each track's module counts it. The
    // answer is the conductor's time between calls.
    beat_top_ = !beat_top_;
    if (beat_top_)
    {
        conductor_->CountBeat();
    }

    return conductor_->File().poll;
}

bool Performer::ConductorDone() const
{
    // A conductor moves each track through its modules, then draws its last module's phrases at random without end. A
    // piece with a conductor plays on until each track has played its last module for the module's beats.
    return !conductor_ || conductor_->Done();
}

} // namespace ntdlib::sequence_export::jaudio
