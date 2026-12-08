// SPDX-License-Identifier: MIT

#include "ntdlib/dse/driver.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "xsflib/bytes.h"
#include "xsflib/text.h"

#include "common/magic.h"
#include "driver_state.h"
#include "ntdlib/dse/formats.h"
#include "ntdlib/dse/tables.h"
#include "ntdlib/ntr/snd/driver.h"
#include "ntdlib/rvl/ax/pb.h"

namespace ntdlib::dse
{

using ntdlib::detail::HasMagic;
using ntr::snd::CommandId;

namespace
{

// Applies the changes that `update` flags to `channel` of `synth`: 0x10 its bend, 0x20 its volume and 0x40 its pan.
void ApplyUpdate(Channel& channel, const Synth& synth, uint16_t update)
{
    if (update & 0x10)
    {
        channel.bend =
            static_cast<uint16_t>(synth.bend + channel.tuning + static_cast<int16_t>(channel.bend_fade.current >> 16));
    }
    if (update & 0x20)
    {
        const int32_t product =
            Wrap(int64_t{synth.combined_volume} * ((channel.volume_fade.current >> 16) * channel.expression));
        channel.volume = static_cast<uint16_t>(product / (127 * 127));
    }
    if (update & 0x40)
    {
        channel.pan = static_cast<int16_t>(synth.pan - 0x40 + (channel.pan_fade.current >> 16));
    }
}

// The volume that the voice update gives `voice`'s hardware channel at envelope level `level` (0x02074194): the
// product of the channel's volume, the note's volume and the level, divided by 8032, squared and divided by 512.
int32_t HardwareVolume(const Channel& channel, const Voice& voice, int32_t level)
{
    const int32_t note = std::clamp(voice.note_volume + (voice.lfos.outputs[2] >> 6), 0, 0x7F);
    const int32_t product = Wrap(int64_t{channel.volume} * note * level);
    const int32_t scaled = product / 8032;
    return Wrap(int64_t{scaled} * scaled) / 512;
}

// The revolution build's level of `voice` on AX at envelope level `level` (0x80150B00): from the channel's volume, and
// the note's volume moved by the volume LFO's output over 64.
uint16_t AxLevel(const Channel& channel, const Voice& voice, uint8_t level)
{
    return RevolutionLevel(channel.volume, voice.note_volume + (voice.lfos.outputs[2] >> 6), level);
}

// The values of an LFO's settings.
LfoValues ValuesOf(const LfoSettings& lfo)
{
    return {.type = lfo.type,
            .output = lfo.output,
            .waveform = lfo.waveform,
            .amplitude = lfo.amplitude,
            .phase_ms = lfo.phase_ms,
            .delay_ms = lfo.delay_ms,
            .envelope_ms = lfo.envelope_ms};
}

} // namespace

void Driver::State::StepVoices()
{
    for (int i = 0; i < voice_count; i++)
    {
        Voice& voice = VoiceAt(i);
        const int8_t level = voice.envelope.Tick(tick);
        if (static_cast<int8_t>(voice.envelope.active) == 1)
        {
            voice.flags |= StepLfos(voice.lfos);
            if (voice.envelope.state == kReleaseEnd)
            {
                voice.envelope.state = kDone;
                voice.flags |= 2;
            }
            if ((voice.state & 0xFF) != static_cast<uint8_t>(level))
            {
                voice.flags |= 0x20;
            }
        }
        voice.state = (voice.state & ~uint32_t{0xFF}) | static_cast<uint8_t>(level);
    }
}

uint16_t Driver::State::UpdateChannel(Channel& channel)
{
    const Synth& synth = *channel.synth;
    const uint16_t update = channel.update | synth.update;
    ApplyUpdate(channel, synth, update);

    return update;
}

void Driver::State::UpdateChannels(Synth& synth)
{
    for (Channel& channel : synth.channels)
    {
        const uint16_t update = channel.update | synth.update;
        if (update == 0)
        {
            continue;
        }

        ApplyUpdate(channel, synth, update);
        ForEachVoice(channel, [update](Voice& voice) { voice.flags |= update; });
        channel.update = 0;
    }
    synth.update = 0;
}

void Driver::State::UpdateVoices()
{
    if (build == Build::kMiddle || build == Build::kLateMiddle)
    {
        for (int i = 0; i < voice_count; i++)
        {
            Voice& voice = VoiceAt(i);
            if (voice.channel != nullptr)
            {
                voice.flags |= UpdateChannel(*voice.channel);
            }
        }
    }
    if (Earlier())
    {
        if (song)
        {
            UpdateChannels(song->synth);
        }
        for (const OwnedSequence& effect : effects)
        {
            UpdateChannels(effect->synth);
        }
    }
    for (int i = 0; i < voice_count; i++)
    {
        Voice& voice = VoiceAt(i);
        if (voice.channel == nullptr || voice.flags == 0)
        {
            continue;
        }
        const Channel& channel = *voice.channel;
        if (voice.flags & 0x10)
        {
            const auto pitch =
                static_cast<uint16_t>(channel.bend + voice.note_key + voice.key_bend + voice.lfos.outputs[1]);
            voice.timer = VoiceTimer(pitch, voice.Format());
        }
        if (voice.flags & 0x20)
        {
            voice.volume = HardwareVolume(channel, voice, static_cast<int32_t>(voice.state & 0xFF));
        }
        if (voice.flags & 0x40)
        {
            int32_t pan = voice.wave_pan - 0x40 + channel.pan + (voice.lfos.outputs[3] >> 6);
            pan = std::clamp(pan, 0, 0x7F);
            voice.pan = tables::kPanCurve[pan];
        }
    }
}

void Driver::State::WriteCommands(ntr::snd::CommandList& list)
{
    if (revolution)
    {
        SetAxVoices();
        return;
    }

    for (int i = 0; i < voice_count; i++)
    {
        Voice& voice = VoiceAt(i);
        const uint16_t flags = voice.flags;
        if (flags == 0)
        {
            continue;
        }
        if (flags & 1)
        {
            switch (voice.Format())
            {
            case 0:
            case 1:
            case 2:
                list.push_back(ntr::snd::CommandOf(
                    ntr::snd::PcmChannelSetup{.channel = voice.index,
                                              .data = voice.Address(),
                                              .format = voice.Format(),
                                              .loop = static_cast<int8_t>(voice.sample[5]) != 0 ? 1 : 2,
                                              .loop_start = static_cast<int>(xsflib::LoadLe32(&voice.sample[0x18])),
                                              .loop_length = static_cast<int>(xsflib::LoadLe32(&voice.sample[0x1C])),
                                              .volume = voice.volume,
                                              .timer = voice.timer,
                                              .pan = voice.pan}));
                break;
            case 3:
                list.push_back(ntr::snd::CommandOf(ntr::snd::PsgChannelSetup{.channel = voice.index,
                                                                             .duty = voice.sample[9],
                                                                             .volume = voice.volume,
                                                                             .timer = voice.timer,
                                                                             .pan = voice.pan}));
                break;
            case 4:
                list.push_back(ntr::snd::CommandOf(ntr::snd::NoiseChannelSetup{
                    .channel = voice.index, .volume = voice.volume, .timer = voice.timer, .pan = voice.pan}));
                break;
            default:
                break;
            }
            MarkStarted(voice);
        }
        else
        {
            uint16_t update = flags;
            if (update & 2)
            {
                MarkStopped(voice);
                update = 0;
            }
            if (update & 0x10)
            {
                list.push_back({CommandId::kChannelTimer,
                                {static_cast<uint32_t>(voice.bit), static_cast<uint32_t>(voice.timer), 0, 0}});
            }
            if (update & 0x20)
            {
                list.push_back({CommandId::kChannelVolume,
                                {static_cast<uint32_t>(voice.bit), static_cast<uint32_t>(voice.volume), 0, 0}});
            }
            // The oldest build's writer sends no pan (0x020C4DDC in Luminous Arc's ARM9 binary). A voice's pan changes
            // only when the voice starts.
            if ((update & 0x40) && build != Build::kOldest)
            {
                list.push_back({CommandId::kChannelPan,
                                {static_cast<uint32_t>(voice.bit), static_cast<uint32_t>(voice.pan), 0, 0}});
            }
        }
        voice.flags = 0;
    }

    last_start_mask = start_mask;
    if (start_mask != 0 || Earlier())
    {
        list.push_back({CommandId::kStartTimer, {static_cast<uint32_t>(start_mask), 0, 0, 0}});
        start_mask = 0;
    }
    // The earlier build keeps a freed voice in the stops of the lists that follow until the voice starts again. The
    // other builds send the stop once (0x02076D24 in Luminous Arc 2's ARM9 binary for the middle builds).
    if ((stop_mask | deallocated_mask) != 0 || Earlier())
    {
        list.push_back({CommandId::kStopTimer, {static_cast<uint32_t>(stop_mask | deallocated_mask), 0, 0, 0}});
        if (!Earlier())
        {
            deallocated_mask = 0;
        }
        stop_mask = 0;
    }
}

void Driver::State::CheckEndedChannels(uint64_t channel_status)
{
    // The revolution build checks only a voice that has an AX voice (SSD's record + 0x154, 0x8015107C). A note that a
    // later note of the same key releases in the same tick, before SSD starts it on AX, has none. Its envelope goes on
    // releasing, silent, until a note takes the voice or the release ends. In Pokémon Fushigi no Dungeon: Ikuzo! Arashi
    // no Bōkendan, such a record releases from level 125 with no AX voice (+0x154 is 0, 0x80321710). The check frees
    // the AX voice of a voice whose envelope it stops (0x801510AC).
    uint64_t status = channel_status | last_start_mask;
    for (int i = 0; i < voice_count; i++)
    {
        Voice& voice = VoiceAt(i);
        // The game's record of a held voice is active, and plays.
        const bool checked = (held_mask & voice.bit) == 0 && (!revolution || voice.ax_voice);
        if (checked && static_cast<int8_t>(voice.envelope.active) == 1)
        {
            if (!(status & 1))
            {
                voice.envelope.Stop();
                voice.state &= ~uint32_t{0xFFFF};
                voice.ax_voice = false;
            }
        }
        else if (checked && (status & 1))
        {
            MarkStopped(voice);
        }
        status >>= 1;
    }
}

void Driver::State::SetAxVoices()
{
    for (int i = 0; i < voice_count; i++)
    {
        Voice& voice = VoiceAt(i);
        const uint16_t flags = voice.flags;
        if (flags & 1)
        {
            // 0x80151828: AX starts the wave from its first sample at the voice's ratio.
            voice.ratio = RevolutionRatio(voice.frequency);
            voice.position = 0;
            voice.ax_voice = true;
            voice.ax_playing = true;
            voice.ax_running = true;
            MarkStarted(voice);
        }
        else if (flags & 2)
        {
            MarkStopped(voice);
        }
        else if ((flags & 0x10) && voice.ax_playing)
        {
            voice.ratio = RevolutionRatio(voice.frequency);
        }
        voice.flags = 0;
    }

    last_start_mask = start_mask;
    start_mask = 0;
    stop_mask = 0;
    deallocated_mask = 0;
}

uint64_t Driver::State::AxRunning() const
{
    uint64_t running = 0;
    for (const Voice& voice : voices)
    {
        if (voice.ax_running)
        {
            running |= voice.bit;
        }
    }

    return running;
}

void Driver::State::PlayAxFrame()
{
    // AX copies the state of each voice that the DSP has ended into its AXVPB at the start of the next frame, before
    // the callback that wakes SSD. Line Attack Heroes shows it: a voice that SSD starts in tick 1 plays a one-shot wave
    // of 3,801 samples at a ratio of 0.75. The DSP's PB shows it stopped after the frame of tick 54, its 53rd. Its
    // AXVPB shows it stopped only in tick 55, and SSD's check of its voices frees it then (0x8015104C).
    for (int i = 0; i < voice_count; i++)
    {
        Voice& voice = VoiceAt(i);
        voice.ax_running = voice.ax_running && voice.ax_playing;
        if (!voice.ax_playing)
        {
            continue;
        }

        voice.position += uint64_t{voice.ratio} * rvl::ax::kSamplesPerFrame;
        if (!voice.wave_loops && (voice.position >> 16) >= voice.wave_samples)
        {
            voice.ax_playing = false;
        }
    }
}

void Driver::State::ReadWaveHeader(Voice& voice, const Bank& bank)
{
    // Every bank of the known titles contains its samples in DSP ADPCM. A wave without a header in its bank, which SSD
    // never meets, plays until the driver stops it. So does a wave of a bank that has no headers: one without samples,
    // or one of the DS's coding.
    voice.wave_samples = 0;
    voice.wave_loops = true;
    const std::optional<DspWaveHeader> header =
        bank.file != nullptr && bank.file->samples && bank.file->wave_coding == WaveCoding::kDspAdpcm
            ? DspWaveHeaderAt(*bank.file->samples, voice.Address())
            : std::nullopt;
    if (header)
    {
        voice.wave_samples = header->samples;
        voice.wave_loops = header->loops;
    }
}

void Driver::State::UpdateRevolutionVoices()
{
    for (int i = 0; i < voice_count; i++)
    {
        Voice& voice = VoiceAt(i);
        if (voice.channel == nullptr || voice.flags == 0)
        {
            continue;
        }

        const Channel& channel = *voice.channel;
        if (voice.flags & 0x10)
        {
            const int32_t pitch = voice.lfos.outputs[1] + voice.key_bend + channel.bend + voice.note_key;
            voice.frequency = RevolutionFrequency(static_cast<uint16_t>(pitch));
        }
        if (voice.flags & 0x20)
        {
            voice.level = AxLevel(channel, voice, static_cast<uint8_t>(voice.state & 0xFF));
        }
        if (voice.flags & 0x40)
        {
            // The output mode of stereo maps each pan to itself (0x801461B4).
            const int32_t pan = voice.wave_pan - 0x40 + channel.pan + (voice.lfos.outputs[3] >> 6);
            voice.pan_index = static_cast<uint8_t>(std::clamp(pan, 0, 0x7F));
        }
        if (voice.flags & 0x80)
        {
            for (std::size_t bus = 0; bus < voice.send_levels.size(); bus++)
            {
                voice.send_levels[bus] = RevolutionSendLevel(channel.sends[bus], bus_levels[bus]);
            }
        }
    }
}

void Driver::State::Repoint(const State& from)
{
    std::map<const Channel*, Channel*> channels;
    std::map<const Synth*, Synth*> synths;
    const auto pair_sequences = [&](const Sequence& old_one, Sequence& new_one)
    {
        synths[&old_one.synth] = &new_one.synth;
        for (std::size_t i = 0; i < old_one.synth.channels.size(); i++)
        {
            channels[&old_one.synth.channels[i]] = &new_one.synth.channels[i];
        }
    };
    if (from.song)
    {
        pair_sequences(*from.song, *song);
    }
    for (std::size_t i = 0; i < from.effects.size(); i++)
    {
        pair_sequences(*from.effects[i], *effects[i]);
    }

    std::map<const Bank*, Bank*> kept_banks;
    std::map<const std::vector<uint8_t>*, const std::vector<uint8_t>*> programs;
    auto new_one = banks.begin();
    for (auto old_one = from.banks.begin(); old_one != from.banks.end(); ++old_one, ++new_one)
    {
        kept_banks[&*old_one] = &*new_one;
        for (std::size_t i = 0; i < old_one->programs.size(); i++)
        {
            if (old_one->programs[i])
            {
                programs[&*old_one->programs[i]] = &*new_one->programs[i];
            }
        }
    }

    const auto find = [](const auto& map, auto* pointer)
    {
        return pointer == nullptr ? nullptr : map.at(pointer);
    };
    for (Voice& voice : voices)
    {
        voice.channel = find(channels, voice.channel);
    }
    const auto repoint_sequence = [&](Sequence& sequence)
    {
        for (Channel& channel : sequence.synth.channels)
        {
            channel.bank = find(kept_banks, channel.bank);
            channel.instrument = find(programs, channel.instrument);
            channel.synth = find(synths, channel.synth);
        }
        for (TrackState& track : sequence.tracks)
        {
            track.channel = find(channels, track.channel);
        }
    };
    if (song)
    {
        repoint_sequence(*song);
    }
    for (const OwnedSequence& effect : effects)
    {
        repoint_sequence(*effect);
    }
}

Sequence* Driver::State::Followed() const
{
    return followed == kSong ? song.get() : effects.at(static_cast<std::size_t>(followed)).get();
}

Hang::Hang(int track, uint32_t offset)
    : std::runtime_error("track " + std::to_string(track) + " runs " + std::to_string(kCommandBudget) +
                         " commands in a tick without waiting, up to offset " + xsflib::Hex(offset, 0, true) +
                         ": the sequence hangs"),
      track_(track),
      offset_(offset)
{
}

int Hang::TrackIndex() const
{
    return track_;
}

uint32_t Hang::Offset() const
{
    return offset_;
}

Driver::Driver(Build build, int tick_microseconds, xsflib::KnownBugs bugs) : state_(std::make_unique<State>())
{
    State& s = *state_;
    s.bugs = bugs;
    s.revolution = build == Build::kRevolution;
    s.build = RulesOf(build);
    s.tick = static_cast<int16_t>(tick_microseconds);
    s.defaults[7] = 100;
    s.defaults[10] = 0x40;
    s.defaults[11] = 0x7F;
    s.global_volumes.fill(0x7F);
    s.global_volumes[0] = 0;
    for (std::size_t i = 0; i < s.notes.size(); i++)
    {
        s.notes[i].next = i + 1 < s.notes.size() ? static_cast<int>(i + 1) : kNone;
        s.notes[i].duration = -1;
    }
    s.free_notes = 0;
    // SSD's settings give it voices 0 to 63 by default (0x8014516C). A title may give it fewer (SetVoiceCount).
    s.voice_count = s.revolution ? kRevolutionVoices : kVoices;
    s.voices.resize(static_cast<std::size_t>(s.voice_count));
    for (int i = 0; i < s.voice_count; i++)
    {
        Voice& voice = s.VoiceAt(i);
        voice.index = static_cast<uint16_t>(i);
        voice.bit = uint64_t{1} << i;
    }
    // The pool of the sound effects' sequences (0x0206E920).
    for (int i = 0; i < kEffectSequences; i++)
    {
        s.effects.emplace_back(s.MakeSequence(kEffectTracks, kEffectTracks));
    }
}

Driver::~Driver() = default;

Driver::Driver(const Driver& other) : state_(std::make_unique<State>(*other.state_))
{
    state_->Repoint(*other.state_);
}

Driver& Driver::operator=(const Driver& other)
{
    if (this != &other)
    {
        auto copy = std::make_unique<State>(*other.state_);
        copy->Repoint(*other.state_);
        state_ = std::move(copy);
    }
    return *this;
}

void Driver::HoldVoices(uint16_t voices)
{
    state_->held_mask = voices;
}

void Driver::SetBusLevel(int bus, uint8_t level)
{
    state_->bus_levels.at(static_cast<std::size_t>(bus)) = level;
    for (Voice& voice : state_->voices)
    {
        if (voice.channel != nullptr)
        {
            voice.flags |= 0x80;
        }
    }
}

void Driver::SetVoiceCount(int count)
{
    if (!state_->revolution)
    {
        if (count < 1 || count > kVoices)
        {
            throw std::invalid_argument("DSE's voices must be from 1 to 16");
        }
        // The records of all 16 voices stay (0x020743DC keeps 16 at +0x2C). The driver's loops take `count` (+0x2E).
        state_->voice_count = count;
        return;
    }
    if (count < 1 || count > kRevolutionVoices)
    {
        throw std::invalid_argument("SSD's voices must be from 1 to 64, in the revolution build");
    }

    state_->voice_count = count;
    state_->voices.resize(static_cast<std::size_t>(count));
}

int Driver::VoiceCount() const
{
    return state_->voice_count;
}

bool Driver::FixedKeyGroupOverflow() const
{
    return state_->fixed_key_group_overflow;
}

std::optional<uint16_t> Driver::AddBank(const WaveBank& bank, uint32_t samples)
{
    Bank kept;
    kept.id = bank.Id();
    if (state_->BankById(kept.id) != nullptr)
    {
        return std::nullopt;
    }
    kept.file = &bank;
    kept.wave_count = static_cast<int16_t>(xsflib::LoadLe16(&bank.header[0x46]));
    kept.program_count = static_cast<int16_t>(xsflib::LoadLe16(&bank.header[0x48]));
    kept.key_group_count = bank.header[0x4A];
    if (bank.header[0x4B] == 2)
    {
        kept.main_bank = xsflib::LoadLe16(&bank.header[0x40]);
    }
    kept.samples = bank.samples ? samples : 0;
    for (const std::optional<WaveInfo>& wave : bank.waves)
    {
        kept.waves.push_back(wave ? std::optional(wave->bytes) : std::nullopt);
    }
    if (bank.instruments)
    {
        for (const std::optional<Program>& program : bank.instruments->programs)
        {
            if (!program)
            {
                kept.programs.emplace_back();
                continue;
            }
            kept.programs.emplace_back(program->Bytes());
        }
    }
    state_->banks.push_back(std::move(kept));
    return state_->banks.back().id;
}

uint32_t Driver::PlaceWaves(uint16_t id, const WaveBank& main_bank, uint32_t address)
{
    Bank* bank = state_->BankById(id);
    if (bank == nullptr)
    {
        throw std::runtime_error("no bank of that id is loaded");
    }
    uint32_t total = 0;
    uint32_t place = address;
    for (int i = 0; i < bank->wave_count; i++)
    {
        const auto index = static_cast<std::size_t>(i);
        if (index >= bank->waves.size() || !bank->waves[index])
        {
            continue;
        }
        std::array<uint8_t, WaveInfo::kSize>& wave = *bank->waves[index];
        xsflib::StoreLe32(&wave[0x24], place);
        if (index >= main_bank.waves.size() || !main_bank.waves[index])
        {
            continue;
        }
        const uint32_t size = (xsflib::LoadLe32(&wave[0x2C]) + xsflib::LoadLe32(&wave[0x28])) << 2;
        total += size;
        place += size;
    }
    return total;
}

void Driver::PlaySong(const Song& song, const StartParameters& parameters)
{
    State& s = *state_;
    if (s.song)
    {
        s.FreeAllVoices(s.song->synth);
        s.FreeHeldNotes(s.song->synth);
    }
    auto file = std::make_shared<const std::vector<uint8_t>>(song.Write());
    constexpr std::size_t kInfo = Song::kHeaderSize + 16;

    // The driver's load of a song: the sequence, its synth and its tracks (0x0206D808).
    std::unique_ptr<Sequence> sequence = s.MakeSequence((*file)[kInfo + 6], (*file)[kInfo + 7]);
    Sequence& q = *sequence;
    q.id = 0x10000 + uint32_t{xsflib::LoadLe16(&(*file)[0x0E])};
    q.file = std::move(file);
    s.LoadSequence(q, kInfo);
    q.unknown_a = 0;
    s.song = OwnedSequence(std::move(sequence));

    // The start of the song from its beginning (0x0206D9BC). The earlier build then resets the channels again, without
    // a bank (0x02060C04 in Explorers of Time's ARM9 binary). The oldest build doesn't (0x020C00AC in Luminous Arc's).
    s.RestartSequence(q);
    if (s.build == Build::kEarlier)
    {
        s.ResetChannels(q.synth, -1, q.id);
    }
    q.volume.current = 0;
    q.volume.ticks = 0;
    q.muted = 0;
    s.StartSequence(q, 0, 0, parameters);
}

std::optional<uint16_t> Driver::AddEffects(const SoundEffects& effects)
{
    State& s = *state_;
    EffectBank bank;
    bank.id = xsflib::LoadLe16(&effects.header[0x0E]);
    if (s.EffectBankById(bank.id) != nullptr)
    {
        return std::nullopt;
    }
    bank.file = std::make_shared<const std::vector<uint8_t>>(effects.Write());
    const std::vector<uint8_t>& bytes = *bank.file;
    bank.count = static_cast<int16_t>(xsflib::LoadLe16(&bytes[0x30]));
    if (bytes[0x35] != 0)
    {
        // The chunks up to the end chunk: the driver keeps where the seq chunk's data starts.
        std::size_t at = SoundEffects::kHeaderSize;
        while (at + 16 <= bytes.size() && !HasMagic(std::span(bytes).subspan(at), "eod "))
        {
            if (HasMagic(std::span(bytes).subspan(at), "seq "))
            {
                bank.sequences = at + 16;
            }
            const uint32_t alignment = bytes[at + 8];
            if (alignment == 0)
            {
                throw std::runtime_error("a chunk's alignment is 0");
            }
            at += (xsflib::LoadLe32(&bytes[at + 12]) + 16 + alignment - 1) & ~(alignment - 1);
        }
    }
    s.effect_banks.push_back(std::move(bank));
    return s.effect_banks.back().id;
}

bool Driver::PlayEffect(uint16_t bank, uint16_t index, const StartParameters& parameters, uint16_t handle)
{
    State& s = *state_;
    const EffectBank* kept = s.EffectBankById(bank);
    if (kept == nullptr)
    {
        return false;
    }
    const std::optional<std::size_t> at = s.EffectAt(*kept, static_cast<int16_t>(index));
    if (!at)
    {
        return false;
    }
    if (*at + SequenceInfo::kSize > kept->file->size())
    {
        throw std::runtime_error("a sound effect's settings lie past the end of its bank");
    }
    const std::span<const uint8_t> settings = std::span(*kept->file).subspan(*at, SequenceInfo::kSize);
    const uint32_t id = bank | uint32_t{index} << 16;
    const uint8_t group = settings[0x1A];
    const int stop = (settings[0x18] & 1) == 0 ? 1 : 0;
    bool refused = false;
    if (parameters.flags & 0x40)
    {
        refused = s.HandlePlays(handle, stop);
    }
    else if (group == 0)
    {
        refused = s.TooManyInstances([id](const Sequence& q) { return q.id == id; }, settings[0x1C], stop);
    }
    else
    {
        refused = s.TooManyInstances([group](const Sequence& q) { return q.group == group; }, settings[0x1C], stop);
    }
    if (refused)
    {
        return false;
    }
    Sequence* found = s.SequenceForEffect(settings[0x1B]);
    if (found == nullptr)
    {
        return false;
    }
    Sequence& q = *found;
    if (q.status[0] == 1)
    {
        s.StopSequence(q, 0, 1);
    }
    q.id = id;
    q.file = kept->file;
    s.ClearTracks(q);
    if (!s.LoadSequence(q, *at))
    {
        return false;
    }
    s.RestartSequence(q);
    q.volume.current = 0;
    q.volume.ticks = 0;
    q.unknown9 = kept->unknown18;
    // The driver's mute (0x0206C688) and the bank's byte. The model keeps the mute off.
    q.muted = 0;
    q.unknown_a = 1;
    s.StartSequence(q, handle, group, parameters);
    return true;
}

void Driver::StopSong(uint32_t ms)
{
    if (state_->song)
    {
        state_->StopSequence(*state_->song, ms, 0);
    }
}

void Driver::StopEffect(uint16_t bank, uint16_t index, uint16_t handle, uint32_t ms)
{
    const uint32_t id = bank | uint32_t{index} << 16;
    for (const OwnedSequence& q : state_->effects)
    {
        if (q->status[0] == 1 && q->id == id && (handle == 0 || q->handle == handle))
        {
            state_->StopSequence(*q, ms, 1);
        }
    }
}

void Driver::StopHandle(uint16_t handle, uint32_t ms)
{
    for (const OwnedSequence& q : state_->effects)
    {
        if (q->status[0] == 1 && q->handle == handle)
        {
            state_->StopSequence(*q, ms, 1);
        }
    }
}

void Driver::StopEffects(uint32_t ms)
{
    for (const OwnedSequence& q : state_->effects)
    {
        if (q->status[0] == 1)
        {
            state_->StopSequence(*q, ms, 1);
        }
    }
}

ntr::snd::CommandList Driver::Tick(uint16_t channel_status)
{
    State& s = *state_;
    s.total_ticks++;
    if (s.revolution)
    {
        s.PlayAxFrame();
    }
    if (s.song)
    {
        s.StepSequence(*s.song);
    }
    for (const OwnedSequence& effect : s.effects)
    {
        s.StepSequence(*effect);
    }
    s.StepVoices();
    if (s.revolution)
    {
        s.UpdateRevolutionVoices();
    }
    else
    {
        s.UpdateVoices();
    }
    s.WriteCommands(s.commands);
    s.CheckEndedChannels(s.revolution ? s.AxRunning() : channel_status);
    ntr::snd::CommandList list = std::move(s.commands);
    s.commands.clear();
    return list;
}

bool Driver::Playing() const
{
    return state_->song && state_->song->status[0] != 0;
}

int Driver::EffectsPlaying() const
{
    int count = 0;
    for (const OwnedSequence& effect : state_->effects)
    {
        count += effect->status[0] != 0 ? 1 : 0;
    }
    return count;
}

void Driver::ReleaseFollowedNotes()
{
    Sequence* sequence = state_->Followed();
    if (sequence == nullptr)
    {
        return;
    }
    for (Channel& channel : sequence->synth.channels)
    {
        // A build without a list of notes counts down each voice's duration, and the others each note's. A voice or a
        // note that holds has none to count down.
        state_->ForEachVoice(channel,
                             [](Voice& voice)
                             {
                                 if (voice.duration > 0)
                                 {
                                     voice.duration = 1;
                                 }
                             });
        for (int n = channel.held; n != kNone; n = state_->NoteAt(n).next)
        {
            Note& note = state_->NoteAt(n);
            if (note.duration > 0)
            {
                note.duration = 1;
            }
        }
    }
}

void Driver::Follow(int sequence)
{
    if (sequence != kSong && (sequence < 0 || static_cast<std::size_t>(sequence) >= state_->effects.size()))
    {
        throw std::out_of_range("the pool of sound effects has no sequence " + std::to_string(sequence));
    }
    state_->followed = sequence;
}

void Driver::SetHooks(SequenceHooks hooks)
{
    state_->hooks = std::move(hooks);
}

const SequenceHooks& Driver::GetHooks() const
{
    return state_->hooks;
}

bool Driver::SequencePlays() const
{
    const Sequence* sequence = state_->Followed();
    return sequence && sequence->status[0] != 0;
}

uint32_t Driver::SequenceTick() const
{
    const Sequence* sequence = state_->Followed();
    return sequence ? static_cast<uint32_t>(sequence->sequencer_ticks) : 0;
}

uint16_t Driver::SequenceTimebase() const
{
    const Sequence* sequence = state_->Followed();
    return sequence ? static_cast<uint16_t>(sequence->ticks_per_eighth << 3) : 0;
}

int32_t Driver::SequenceTempo() const
{
    const Sequence* sequence = state_->Followed();
    return sequence ? sequence->microseconds_per_beat : 0;
}

int Driver::ChannelCount() const
{
    const Sequence* sequence = state_->Followed();
    return sequence ? static_cast<int>(sequence->synth.channels.size()) : 0;
}

ChannelView Driver::GetChannel(int channel) const
{
    const Sequence* followed = state_->Followed();
    if (followed == nullptr)
    {
        return {};
    }
    const Sequence& sequence = *followed;
    const Channel& c = sequence.synth.channels.at(static_cast<std::size_t>(channel));
    ChannelView view{.bank = c.bank_id,
                     .program = c.program,
                     .has_program = c.instrument != nullptr,
                     .volume = static_cast<uint8_t>(c.volume_fade.current >> 16),
                     .expression = c.expression,
                     .synth_volume = sequence.synth.combined_volume,
                     .voices_volume = c.volume,
                     .pan = c.pan,
                     .bend = c.bend,
                     .key_bend = c.key_bend,
                     .bend_range = c.bend_range,
                     .damper = (c.flags & 1) != 0,
                     .jitter = c.jitter,
                     .random_keys = c.random_high != 0,
                     .lfo_level = c.lfo_level,
                     .sends = c.sends};
    for (std::size_t i = 0; i < c.lfos.size(); i++)
    {
        view.lfos[i] = ValuesOf(c.lfos[i]);
    }
    if (c.envelope.use != 0)
    {
        const EnvelopeParameters& e = c.envelope;
        view.envelope = {.multiplier = e.multiplier,
                         .attack_begin = e.attack_begin,
                         .attack_time = e.attack_time,
                         .decay_time = e.decay_time,
                         .sustain_level = e.sustain_level,
                         .hold_time = e.hold_time,
                         .sustain_time = e.sustain_time,
                         .release_time = e.release_time};
    }
    return view;
}

int Driver::TrackCount() const
{
    const Sequence* sequence = state_->Followed();
    return sequence ? sequence->track_slots : 0;
}

bool Driver::TrackPlays(int track) const
{
    const Sequence* sequence = state_->Followed();
    return sequence && sequence->tracks.at(static_cast<std::size_t>(track)).playing == 1;
}

std::optional<int32_t> EnvelopeTicks(uint8_t multiplier, uint8_t index, int tick_microseconds)
{
    if (index == 0x7F)
    {
        return std::nullopt;
    }
    return SlideTicks(multiplier, index, static_cast<int16_t>(tick_microseconds));
}

std::vector<uint8_t> EnvelopeLevels(const EnvelopeValues& values, int tick_microseconds, int ticks,
                                    std::optional<int> release)
{
    const auto tick = static_cast<int16_t>(tick_microseconds);
    Envelope envelope;
    envelope.parameters.Reset();
    envelope.parameters.use = 1;
    envelope.parameters.multiplier = values.multiplier;
    envelope.parameters.attack_begin = values.attack_begin;
    envelope.parameters.attack_time = values.attack_time;
    envelope.parameters.decay_time = values.decay_time;
    envelope.parameters.sustain_level = values.sustain_level;
    envelope.parameters.hold_time = values.hold_time;
    envelope.parameters.sustain_time = values.sustain_time;
    envelope.parameters.release_time = values.release_time;
    envelope.Start(tick);

    std::vector<uint8_t> levels;
    levels.reserve(static_cast<std::size_t>(std::max(ticks, 0)));
    for (int k = 0; k < ticks; k++)
    {
        if (release && k == *release)
        {
            envelope.Release(tick);
        }
        levels.push_back(static_cast<uint8_t>(std::max<int8_t>(envelope.Tick(tick), 0)));
    }
    return levels;
}

int32_t RevolutionFrequency(uint16_t pitch)
{
    const uint8_t place = tables::kKeyPlaces[(pitch >> 8) & 0x7F];
    const uint32_t frequency = tables::kRevolutionFrequencies[(pitch & 0xFF) + ((place & 0xF) << 8)];
    const int shift = 4 - (place >> 4);
    return static_cast<int32_t>(shift >= 0 ? frequency >> shift : frequency << -shift);
}

uint32_t RevolutionRatio(int32_t frequency)
{
    // Single precision, as SSD computes it: the frequency over 32,000, then times 65,536, truncated.
    const float ratio = static_cast<float>(frequency) / 32000.0f;
    const float scaled = 65536.0f * ratio;
    return scaled <= 0.0f ? 0 : static_cast<uint32_t>(scaled);
}

uint16_t RevolutionLevel(uint16_t channel_volume, int32_t note_volume, uint8_t level)
{
    const int32_t product = Wrap(int64_t{channel_volume} * note_volume);
    const int32_t scaled = std::clamp(Wrap(int64_t{product} << 15) / (127 * 127), 0, 0x8000);
    const int32_t enveloped = Wrap(int64_t{level} * scaled) / 127;
    return static_cast<uint16_t>(Wrap(int64_t{enveloped} * enveloped) / 0x8000);
}

uint16_t RevolutionSendLevel(uint8_t send, uint16_t bus_level)
{
    const int32_t product = Wrap(int64_t{send} * bus_level) / 127;
    return static_cast<uint16_t>(Wrap(int64_t{Wrap(int64_t{product} * product)} << 15) / (127 * 127));
}

std::array<uint16_t, 2> RevolutionMix(uint16_t level, uint8_t pan)
{
    const std::size_t at = 2 * std::min<std::size_t>(pan, 0x7F);
    return {static_cast<uint16_t>(Wrap(int64_t{level} * tables::kRevolutionPanLevels[at]) / 0x8000),
            static_cast<uint16_t>(Wrap(int64_t{level} * tables::kRevolutionPanLevels[at + 1]) / 0x8000)};
}

int32_t VoiceTimer(uint16_t pitch, uint8_t format)
{
    const uint8_t place = tables::kKeyPlaces[(pitch >> 8) & 0x7F];
    uint32_t frequency = tables::kSemitoneFrequencies[(pitch & 0xFF) + ((place & 0xF) << 8)];
    const int shift = 4 - (place >> 4);
    frequency = shift >= 0 ? frequency >> shift : frequency << -shift;
    auto divisor = static_cast<int32_t>(frequency);
    if (format >= 3)
    {
        divisor /= 16;
    }
    return Divide(0x00FFB0FF, divisor);
}

VoiceView Driver::GetVoice(int voice) const
{
    const Voice& v = state_->voices.at(static_cast<std::size_t>(voice));
    VoiceView view;
    if (v.channel == nullptr)
    {
        return view;
    }
    view.allocated = true;
    const Sequence* followed = state_->Followed();
    view.followed = followed && v.channel->synth == &followed->synth;
    view.channel = v.channel->index;
    view.track = v.track;
    view.note = v.note;
    view.key = v.key;
    view.started = static_cast<int8_t>(v.envelope.active) == 1;
    view.releasing = v.envelope.state == kRelease || v.envelope.state == kReleaseEnd;
    view.level = static_cast<uint8_t>(v.state & 0xFF);
    view.note_volume = v.note_volume;
    // StartVoice gives the voice level 0xFF until the next tick steps its envelope. The first update's volume follows
    // from the level of that step, which a copy of the envelope takes.
    int32_t volume = v.volume;
    if (state_->revolution)
    {
        // AX's level out of 32,768 on the scale of the DS's volumes, rounded up: only a level of 0 gives 0.
        uint32_t level = v.level;
        if ((v.state & 0xFF) == 0xFF)
        {
            Envelope next = v.envelope;
            level = AxLevel(*v.channel, v, static_cast<uint8_t>(std::clamp<int32_t>(next.Tick(state_->tick), 0, 0x7F)));
        }
        volume = static_cast<int32_t>((level * 127 + 0x7FFF) / 0x8000);
    }
    else if ((v.state & 0xFF) == 0xFF)
    {
        Envelope next = v.envelope;
        volume = HardwareVolume(*v.channel, v, std::clamp<int32_t>(next.Tick(state_->tick), 0, 0x7F));
    }
    view.volume = static_cast<uint8_t>(std::clamp(volume, 0, 127));
    const Envelope& envelope = v.envelope;
    if (view.releasing)
    {
        if (envelope.ticks != 0x7FFFFFFF)
        {
            view.release_ticks = envelope.ticks;
        }
    }
    else if (envelope.state != kOff && envelope.parameters.release_time != 0x7F)
    {
        view.release_ticks = SlideTicks(envelope.parameters.multiplier, envelope.parameters.release_time, state_->tick);
    }
    view.key_bend = v.key_bend;
    view.jitter = v.jitter;
    view.tuning = static_cast<int16_t>(v.key_base - v.jitter);
    view.wave = v.wave;
    view.format = v.Format();
    view.rate = xsflib::LoadLe32(&v.sample[0x10]);
    view.key_group = static_cast<uint8_t>(v.channel_key_group & 0xFF);
    view.key_group_voices = v.group_voices;
    std::copy_n(v.lfos.outputs.begin(), view.lfo_outputs.size(), view.lfo_outputs.begin());
    view.marks = v.flags;
    if (state_->revolution)
    {
        view.frequency = v.frequency;
        view.ratio = v.ratio;
        view.mix_level = v.level;
        view.pan = v.pan_index;
        view.mix = RevolutionMix(v.level, v.pan_index);
        view.sends = {static_cast<uint16_t>(Wrap(int64_t{v.send_levels[0]} * v.level) / 0x8000),
                      static_cast<uint16_t>(Wrap(int64_t{v.send_levels[1]} * v.level) / 0x8000)};
        view.playing = v.ax_playing;
    }

    return view;
}

std::array<LfoValues, 4> ProgramLfos(const WaveBank& bank, uint16_t program, Build build)
{
    std::array<LfoValues, 4> lfos;
    const auto count = static_cast<int16_t>(xsflib::LoadLe16(&bank.header[0x48]));
    if (!bank.instruments || static_cast<int16_t>(program) < 0 || static_cast<int16_t>(program) >= count ||
        program >= bank.instruments->programs.size() || !bank.instruments->programs[program])
    {
        return lfos;
    }

    const std::vector<uint8_t> bytes = bank.instruments->programs[program]->Bytes();
    for (std::size_t k = 0; k < lfos.size(); k++)
    {
        const std::size_t at = 0x10 + 0x10 * k;
        if (at + 16 <= bytes.size() && TakesLfo(build, std::span(bytes).subspan(at, 16)))
        {
            lfos[k] = ValuesOf(LfoSettings::Read(std::span(bytes).subspan(at, 16)));
        }
    }

    return lfos;
}

} // namespace ntdlib::dse
