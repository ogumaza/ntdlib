// SPDX-License-Identifier: MIT

// Plays a sound archive's sequences on the model of the DS's sound driver (snd::Driver) and on the sound unit, with the
// ARM9's part on the host. The ARM9's part is the SDK's sound archive player. It loads a sequence's files into main
// memory, and it sends the driver the commands that start the sequence.
//
// The player starts the driver, sets up the shared work and gives it to the driver in its first frame. The ARM9's
// SND_Init does the same. Each frame of the driver comes snd::kFrameClocks system clocks after the last. The sound unit
// plays the samples between frames.
//
// The ARM9's part also takes a game's output effect (OutputEffect). Each time the effect's alarm fires, the player
// changes a part of the effect's buffer as the ARM9 does, at the alarm's clock.

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

#include "ntdlib/ntr/main_memory.h"
#include "ntdlib/ntr/snd/driver.h"
#include "ntdlib/ntr/sound.h"
#include "ntdlib/sdat/formats.h"
#include "ntdlib/sdat/heap.h"

namespace ntdlib::ntr
{

// A sequence of a sound archive: a sequence with a file of its own in the archive, or a sequence of a sequence
// archive.
struct SequenceRef
{
    friend bool operator==(const SequenceRef&, const SequenceRef&) = default;

    uint32_t index = 0;                    // the sequence, or the sequence archive
    std::optional<uint32_t> archived = {}; // the sequence's index in the sequence archive
};

// The values that a start gives the variables before the sequence plays. A game's code can write them the same way. The
// others keep their values: the -1 that the ARM9's SND_Init gives them, or what the sequences have written since.
struct Variables
{
    std::array<std::optional<int16_t>, 16> local;  // the player's
    std::array<std::optional<int16_t>, 16> global; // every player's
};

// The SDK's reverb on the capture units (NNS_SndCaptureStartReverb). Channels 1 and 3 play the two halves of a buffer
// in a loop, at pans 0 and 127, while captures 0 and 1 record the mixer's left and right sides into them with the same
// timers. Each side therefore comes back one half's length later, at the channels' volume over 128 (SoundUnit's
// captures).
struct Reverb
{
    uint32_t size = 0x1000; // the buffer's bytes: two halves, each a multiple of 4 bytes
    bool pcm8 = false;      // the halves' format: PCM8, or PCM16
    int sample_rate = 16000;
    int volume = 0; // the channels' volume, 0 to 127
};

// The commands that NNS_SndCaptureStartReverb sends the driver for `reverb`, with its buffer at `buffer`. They lock
// channels 1 and 3, set up each channel and its capture, and start the four together. The channels' timer is 0xFFB0FF
// over the rate, as the SDK works it out. The SDK clears the buffer before it sends them.
snd::CommandList ReverbCommands(const Reverb& reverb, uint32_t buffer);

// The repeats of a capture reverb: each side comes back `delay` seconds later, at `gain` times its level.
struct ReverbEcho
{
    double delay = 0;
    double gain = 0;
};

// The echo of `reverb`, as ReverbCommands sets it up: the delay is a half buffer at the channels' timer, and the gain
// is the channels' volume over 128 (VolumeFactor). None for a volume outside 1 to 127, for halves that aren't words,
// and for a rate that gives no timer.
std::optional<ReverbEcho> EchoOf(const Reverb& reverb);

// The functions that games give the SDK's output effect, by the mode of their sound setting. Each changes a part of
// both halves of the effect's buffer. The functions read and write 16-bit samples. The ARM9 binary of New Super Mario
// Bros. (USA) contains them at 0x02060A40, 0x020608A0, 0x020606A8 and 0x02060660, and their setter at 0x02060AD8.
// Mario Kart DS (USA) contains the same code at 0x0212F59C, 0x0212F3F8, 0x0212F1F8, 0x0212F1AC and 0x0212F638.
enum class OutputMode
{
    // Changes nothing.
    kNone = 0,

    // From the part's end down, each sample adds the difference of the sides two samples earlier, before their change:
    // the left with a plus, the right with a minus. A sample stops at the limits of 16 bits. The part's first two
    // samples add the last two differences of the part before, each stopped at the limits of 16 bits.
    kSurround = 1,

    // Each side adds a quarter of the other side's sum 24 samples earlier: (sum + 1) >> 2. The sum is that of the
    // sample and the quarter that it took, before it stops at the limits of 16 bits. The quarters of the part's last
    // samples (up to 24) come from the samples after the stop.
    kCrossfeed = 2,

    // Each left sample takes (left + right + 1) >> 1. The right half then takes the left half's samples.
    kMono = 3,
};

// What a function of OutputMode keeps from one part to the next: 24 pairs of words. The surround keeps the last two
// differences in the first two words. The crossfeed keeps a quarter for each of the next 24 samples of each side: the
// left side's in the first word of each pair, the right side's in the second. The games' setter clears them as it
// changes the mode.
using OutputHistory = std::array<int32_t, 48>;

// Changes one part of both halves of the effect's buffer as the function of `mode` does: `left` and `right` hold the
// part's samples, with the same size. The surround requires at least 2 samples.
void ApplyOutputMode(OutputMode mode, std::span<int16_t> left, std::span<int16_t> right, OutputHistory& history);

// The SDK's output effect on the capture units (NNS_SndCaptureStartEffect), with a function of OutputMode. Captures 0
// and 1 record the mixer's left and right sides into the two halves of a buffer. Channels 1 and 3 play the halves in a
// loop with the same timers, at volume 127 and at pans 0 and 127. The output takes channel 1 on the left and channel 3
// on the right in place of the mixer, and neither channel goes to the mixer (SND_SetOutputSelector). The SDK divides
// each half into `interval` parts. Each time a part of each half is full, an alarm of the driver fires and the ARM9
// changes that part. The channels play it on their next pass. The output therefore runs one half's length behind the
// mixer. The captures take 16 bits of the mixer's sum before the master volume.
//
// The SDK's timer is 0xFFB0FF over the rate, plus 16, rounded down to a multiple of 32. At 32,000 Hz the timer is 512.
// The effect then runs at the output's rate (kOutputRate). The alarm's period is a part's samples. Its first tick comes
// one part and 16 samples (PCM16) or 32 samples (PCM8) after the start. The games' setter gives the driver a surround
// decay of 0x3000 with the surround, and of 0 when the surround ends (SND_SetSurroundDecay). The decay lowers the
// channels panned below 24 or above 104, except channels 1 and 3.
struct OutputEffect
{
    OutputMode mode = OutputMode::kSurround;
    uint32_t size = 0x1000; // the buffer's bytes: two halves, each `interval` parts of a multiple of 4 bytes
    bool pcm8 = false;      // the halves' format: PCM8, or PCM16. The function reads 16-bit samples either way
    int sample_rate = 32000;
    int interval = 2;
};

// The commands of the games' setter of the mode, for a change from `from` to `to`: a surround decay of 0 as the
// surround ends, and of 0x3000 as it starts. None when the mode stays.
snd::CommandList OutputModeCommands(OutputMode from, OutputMode to);

// The commands that NNS_SndCaptureStartEffect sends the driver for `effect`, with its buffer at `buffer`. They lock
// channels 1 and 3, set up each channel and its capture, set up alarm 0, send channels 1 and 3 to the output, and start
// the channels, the captures and the alarm together. `alarm_id` counts the alarm's set-ups on the ARM9: 1 for the
// first. The SDK clears the buffer before it sends them. Throws std::invalid_argument for an effect whose halves don't
// divide into parts of a multiple of 4 bytes, or whose rate gives no timer from 32 to 0xFFE0.
snd::CommandList OutputEffectCommands(const OutputEffect& effect, uint32_t buffer, uint8_t alarm_id = 1);

// The channels that a game gives some of a sequence's tracks (NNS_SndPlayerSetTrackAllocatableChannel).
struct TrackChannels
{
    uint16_t tracks = 0; // a bit for each track
    uint16_t channels = 0;
};

// Channels that a game's code locks while a sequence plays (NNS_SndLockChannel), such as those of a stream that it
// prepares, or unlocks (NNS_SndUnlockChannel), as a stream's stop does. The driver takes the change before its frame
// `frame`, counted from the sequence's start: frame 0 is the first frame after ArchivePlayer::Start. A lock stops the
// notes on the channels and keeps the sequence off them. A lock in frame 0 holds the channels from the start, as a
// stream that plays as the sequence starts does.
struct ChannelLock
{
    friend bool operator==(const ChannelLock&, const ChannelLock&) = default;

    uint64_t frame = 0;
    uint16_t channels = 0;
    bool unlock = false;
};

// The driver's command of a lock or an unlock.
snd::CommandList ChannelLockCommands(const ChannelLock& lock);

// What a game's code sets as it starts a sequence: the values of the variables, the channels that the archive's
// players give their sequences' tracks, other channels for some tracks, and the capture units' reverb or output effect.
// A game's profile gives them. The default plays the sequence as the archive gives it.
struct GameSettings
{
    Variables variables = {};

    // The channels of the archive's players, by the player's number, in place of the archive's. The SDK takes the
    // archive's in NNS_SndArcPlayerSetup, and a game changes them with NNS_SndPlayerSetAllocatableChannel. As with the
    // archive's, 0 leaves the tracks with the channels that the sequence's preparation gives them.
    std::map<uint32_t, uint16_t> channels = {};

    // The channels that the game gives some tracks once it has started the sequence, in this order.
    std::vector<TrackChannels> track_channels = {};

    std::optional<Reverb> reverb = {};

    // The SDK runs the reverb or the output effect, not both.
    std::optional<OutputEffect> effect = {};
};

// Lists of the driver's commands that a game's code sends once a sequence has run `tick` ticks (the player's tick
// counter that NNS_SndPlayerGetTick reads), such as the steps of a fade. The game's code runs once in each of its
// frames. Such a frame lasts `video_frames` frames of the screen (kFrameCycles system clocks each). The first such
// frame starts together with the sequence. The first of those frames that reads a count of `tick` or more starts the
// lists. Each of its later frames sends the next list. The driver takes each list before its next frame. The commands
// address the driver's player 0.
struct TickCommands
{
    friend bool operator==(const TickCommands&, const TickCommands&) = default;

    uint32_t tick = 0;
    uint32_t video_frames = 1;
    std::vector<snd::CommandList> frames = {};
};

// How far the lists of a host's TickCommands have been sent. Before each of the driver's frames, the host calls
// SendDue. A frame of the game's code reads the count of the ticks that the sequence's player has run
// (NNS_SndPlayerGetTick) and sends its list as it starts. The game's code takes no time. The driver takes the list
// before its next frame.
class TickListProgress
{
public:
    TickListProgress() = default;

    // Progress for `lists` TickCommands, none of them sent.
    explicit TickListProgress(std::size_t lists) : progress_(lists)
    {
    }

    // Sends with `send` each list of `tick_commands` whose frame of the game's code starts by `now`, the system clocks
    // of the driver's frames run so far. Those frames read `ticks`. Returns whether any TickCommands sent its last
    // list.
    template <typename Send>
    bool SendDue(std::span<const TickCommands> tick_commands, uint64_t now, uint32_t ticks, Send&& send)
    {
        bool finished = false;
        for (std::size_t i = 0; i < tick_commands.size(); i++)
        {
            const TickCommands& commands = tick_commands[i];
            Progress& progress = progress_[i];
            const uint64_t frame_clocks = uint64_t{std::max(commands.video_frames, 1u)} * kFrameCycles;
            for (; progress.sent < commands.frames.size() && progress.game_frame * frame_clocks <= now;
                 progress.game_frame++)
            {
                if (!progress.started)
                {
                    progress.started = ticks >= commands.tick;
                    continue;
                }

                send(commands.frames[progress.sent]);
                progress.sent++;
                finished = finished || progress.sent == commands.frames.size();
            }
        }

        return finished;
    }

    // Whether every list of `tick_commands` has been sent.
    bool Done(std::span<const TickCommands> tick_commands) const
    {
        for (std::size_t i = 0; i < tick_commands.size(); i++)
        {
            if (progress_[i].sent != tick_commands[i].frames.size())
            {
                return false;
            }
        }

        return true;
    }

private:
    // The game's frame that comes next, whether a frame has read a count of the tick, and the lists sent.
    struct Progress
    {
        uint64_t game_frame = 0;
        bool started = false;
        std::size_t sent = 0;
    };

    std::vector<Progress> progress_;
};

// Loads into `heap` what `sequence` of `archive` requires, and returns the commands that start it on the driver's
// player `player`. The SDK's sound archive player does the same in NNS_SndArcPlayerStartSeq and
// NNS_SndArcPlayerStartSeqArc, and in the NNS_SndMain that follows.
//
// A sequence's bank goes in first, then its file. A sequence archive's file goes in before the bank: the SDK's player
// requires it loaded already. The commands prepare the sequence, give its tracks the channels of the archive's player
// when the player names some, and set its channel priority. `settings` can give the archive's players other channels.
// Then the commands set the variables, set the player's volume to the sequence's when that isn't 127, and start the
// sequence. The track channels of `settings` come last. The reverb and the output effect aren't among the commands:
// ReverbCommands and OutputEffectCommands give them. Throws xsflib::FormatError when the archive has no such sequence,
// or the sequence's file or bank is missing, and std::runtime_error when the files don't fit in the heap.
snd::CommandList StartCommands(sdat::SoundHeap& heap, const sdat::Archive& archive, const SequenceRef& sequence,
                               const GameSettings& settings = {}, int player = 0);

// The commands that give the variables the values in `variables`: the local variables of the driver's player `player`,
// then the global variables. StartCommands gives the same commands. A host sends them while a sequence plays to change
// its variables (ArchivePlayer::Send).
snd::CommandList VariableCommands(const Variables& variables, int player = 0);

// A sequence's label: its name in the archive's SYMB block. Without a name, a sequence's label is SEQ_ and its number,
// and a sequence archive's sequence takes the archive's label, an underscore and its number. A sequence archive's label
// is its name, or SEQARC_ and its number.
std::string Label(const sdat::Archive& archive, const SequenceRef& sequence);

// The archive's sequences, then each sequence of each sequence archive. A sequence archive whose file can't be read
// gives none.
std::vector<SequenceRef> Sequences(const sdat::Archive& archive);

// The first of the archive's sequences (Sequences) whose label (Label) is `label`, or nothing.
inline std::optional<SequenceRef> FindSequence(const sdat::Archive& archive, const std::string& label)
{
    for (const SequenceRef& sequence : Sequences(archive))
    {
        if (Label(archive, sequence) == label)
        {
            return sequence;
        }
    }

    return std::nullopt;
}

// The channels that the SDK's capture reverb and output effect play their buffers on: 1 and 3. ReverbCommands locks
// them for the reverb.
constexpr uint32_t kReverbChannels = 1u << 1 | 1u << 3;

struct ArchivePlayerOptions
{
    snd::Build build = {};

    // Where the driver's frames are: the system clock of the frame that takes the shared work, and the frames before
    // it, each of which steps the driver's random numbers. A player that lines up with the game's driver takes the
    // driver's values. One that stands alone takes 0 for both.
    uint64_t clock = 0;
    uint64_t frames = 0;

    // The state of the driver's random numbers before those frames (snd::Driver::SetRandomState).
    uint32_t random_state = 0x12345678;

    // Mixes in the enhanced mode (SoundUnit::StartEnhanced), with a driver that grows its channels in place of taking a
    // channel whose note sounds before its release (snd::Driver::GrowChannels). RunFrame(std::vector<float>&) then
    // gives each frame's samples. The enhanced mode leaves out the output effect: its channels would play the capture
    // of the console's mixer, at the console's rate and in 16 bits, in place of the enhanced mixer's output.
    bool enhanced = false;

    // In the enhanced mode, keeps the driver to the console's 16 channels: a note takes a channel as on the console,
    // and the driver grows none. A render that follows the console's notes in the enhanced mode takes it.
    bool console_channels = false;
};

class ArchivePlayer
{
public:
    // Where the player keeps the ARM9's data in main memory: the shared work, then the files.
    static constexpr uint32_t kMainMemory = ntr::kMainMemory;
    static constexpr uint32_t kMainMemorySize = ntr::kMainMemorySize;
    static constexpr uint32_t kSharedWork = 0x02001000;
    static constexpr uint32_t kReverbBuffer = 0x02002000;
    static constexpr uint32_t kFiles = 0x02010000;

    // The output effect's buffer takes the reverb's place: the SDK runs one or the other.
    static constexpr uint32_t kEffectBuffer = kReverbBuffer;

    // A player of `archive`'s sequences, whose driver has taken the shared work. The archive must outlive the player.
    explicit ArchivePlayer(const sdat::Archive& archive, const ArchivePlayerOptions& options = {});
    ArchivePlayer(const ArchivePlayer&) = delete;
    ArchivePlayer& operator=(const ArchivePlayer&) = delete;

    // Loads `sequence`'s files and starts it on the driver's player `player` at the next frame, with what a game's code
    // sets before it (see StartCommands). A reverb in `settings` starts in the same frame, before the sequence, with
    // its buffer at kReverbBuffer. A reverb that runs already stops first, as NNS_SndCaptureStartReverb stops it.
    //
    // An output effect in `settings` starts in the same way, with its buffer at kEffectBuffer. The commands of the
    // games' setter of the mode come first (OutputModeCommands). A change of mode clears the function's history. An
    // effect that runs already stops first. NNS_SndCaptureStartEffect stops it the same way. The stop sends the mixer
    // to the output again. The effect's alarms then count from the frame that runs the commands. In the enhanced mode,
    // the player checks the effect and leaves it out.
    //
    // Throws std::invalid_argument for a reverb whose buffer doesn't fit before kFiles or whose halves aren't
    // multiples of 4 bytes, for an output effect whose buffer doesn't fit before kFiles or that OutputEffectCommands
    // refuses, and for settings with both. The SDK refuses a reverb while an output effect runs, and an output effect
    // while a reverb runs. So does the player: it throws std::invalid_argument.
    void Start(const SequenceRef& sequence, const GameSettings& settings = {}, int player = 0);

    // Sends the driver `list`. The driver runs it at the next frame.
    void Send(snd::CommandList list);

    // Plays the samples up to the driver's next frame, appends them to `out`, and runs the frame. Throws
    // std::logic_error in the enhanced mode.
    void RunFrame(std::vector<SoundOutput>& out);

    // Plays the enhanced mode's kEnhancedFrameSamples samples up to the driver's next frame in the same way, the left
    // and the right side in turn. Throws std::logic_error outside the enhanced mode.
    void RunFrame(std::vector<float>& out);

    // Runs the frame in the same way, without mixing the samples (SoundUnit::Run). The player ends the frame in the
    // state that RunFrame(out) leaves. The meters then give 0. A host runs such frames to reach a place in a sequence
    // quickly.
    void RunFrame();

    // Whether commands wait for the next frame, a sequence plays or a channel sounds. While the captures run, the
    // reverb or the output effect plays the capture buffer on channels 1 and 3. Those channels don't count then. The
    // output effect counts only while its buffer or history holds a value other than 0, or held one as the last frame
    // started: until the last sound has passed through the effect.
    bool Busy() const;

    // The system clock of the last frame.
    uint64_t Clock() const;

    const snd::Driver& Driver() const;
    const SoundUnit& Unit() const;
    std::span<const uint8_t> MainMemory() const;

    // Called with each access of the driver to the sound unit's registers.
    std::function<void(const RegisterAccess&)> on_sound_access;

    // Called with each note that a track plays (snd::Driver::on_note).
    std::function<void(const snd::NoteEvent&)> on_note;

    // Called at the start of each tick of a driver's player (snd::Driver::on_tick).
    std::function<void(int player)> on_tick;

    // Sets the driver's hooks for a rip tool's length analysis (snd::Driver::FollowLengths).
    void FollowLengths(snd::LengthHooks hooks, std::set<snd::LoopPlace> endless_loops = {});

    // A host's mute of track `track` (0 to 15) of the driver's player `player`. The driver has no such mute. Its mute
    // (SND_CMD_MUTE_TRACK, or a sequence's 0xD7) changes what the track plays. A muted track plays on as before, and
    // none of the channels of its notes reach the output, their releases included. A channel stays with the track of
    // the note whose voice last started there, until the voice of another track's note starts there or the ARM9's
    // command sets the channel up again. The driver starts the voice of a note in the frame after the note. Until then,
    // the channel plays the old voice for the old track. A change of a mute takes effect at the next frame. The mutes
    // aren't part of a snapshot. They stay through a restore.
    void MuteTrack(int player, int track, bool mute);
    bool IsTrackMuted(int player, int track) const;

    // A host's meters of the 16 tracks of the driver's player `player`, or no meters for -1. The driver has no such
    // meters. A track's meter adds up its channels' output as the mixer adds them (SoundUnit::SetMeters). TrackPeaks
    // gives the peaks of track `track`'s meter in the last frame, left and right, on the scale of 16-bit samples (see
    // AppendPcm16 in sound.h). Without meters, it gives 0. The meters change nothing in the output. They
    // aren't part of a snapshot, and stay through a restore.
    void MeterTracks(int player);
    std::array<int32_t, 2> TrackPeaks(int track) const;

    // The player's state between frames, the output effect's included (see below).
    class Snapshot;

    // Takes a snapshot between frames. `previous` is null or an earlier snapshot of this player.
    Snapshot Save(const Snapshot* previous) const;

    // Returns the player to `snapshot`. Throws std::invalid_argument for another player's snapshot.
    void Restore(const Snapshot& snapshot);

private:
    // The sound unit's registers for the driver.
    class UnitRegisters final : public snd::Registers
    {
    public:
        explicit UnitRegisters(ArchivePlayer& player);

        uint32_t Read(uint32_t address, int size) override;
        void Write(uint32_t address, int size, uint32_t value) override;

    private:
        ArchivePlayer& player_;
    };

    // A running output effect: the state that NNS_SndCaptureStartEffect keeps on the ARM9.
    struct EffectState
    {
        uint32_t size = 0;       // the buffer's bytes
        uint32_t part_bytes = 0; // the bytes of a part of each half
        uint32_t interval = 0;   // the parts of each half
        uint32_t part = 0;       // the part that the next alarm changes
        uint64_t next_alarm = 0; // the system clock of the next alarm
        uint64_t period = 0;     // the alarm's period in system clocks

        // Whether the buffer or the history held a value other than 0 as the last frame started. The channels read
        // ahead of their output (SoundUnit's queue). Their last samples from the buffer can then play in the frame
        // after the buffer contains only zeros.
        bool sounded = false;
    };

    void Play(std::vector<SoundOutput>* out, std::vector<float>* enhanced_out);
    void RunEffect();
    bool EffectSounds() const;
    void OnNote(const snd::NoteEvent& note);

    const sdat::Archive& archive_;
    std::vector<uint8_t> memory_;
    SoundUnit unit_;
    UnitRegisters registers_;
    snd::Driver driver_;
    sdat::SoundHeap heap_;
    uint64_t clock_ = 0;
    std::vector<snd::CommandList> pending_;

    // The track of the note whose voice sounds on each channel: the player's number times 16 plus the track's, or -1.
    // The host's mutes and meters follow it.
    std::vector<int16_t> channel_tracks_ = std::vector<int16_t>(snd::kChannelCount, -1);

    // The track whose note last took each channel, in the same form. The driver starts the voice of the note in the
    // driver frame after the note. The channel plays the old voice until then. Play copies these into channel_tracks_
    // as that driver frame runs.
    std::vector<int16_t> noted_tracks_ = std::vector<int16_t>(snd::kChannelCount, -1);

    // The output effect: the running effect, the mode that the games' setter last set, the history of the mode's
    // function and the count of the alarm's set-ups on the ARM9.
    std::optional<EffectState> effect_;
    OutputMode output_mode_ = OutputMode::kNone;
    OutputHistory history_ = {};
    uint8_t alarm_ids_ = 0;

    std::array<uint16_t, snd::kPlayerCount> muted_ = {}; // each player's muted tracks
    int metered_player_ = -1;
    std::array<std::array<int32_t, 2>, snd::kTracksPerPlayer> peaks_ = {};
};

// The player's state between frames. A snapshot shares the pages of main memory that haven't changed with the snapshot
// before it.
class ArchivePlayer::Snapshot
{
private:
    friend class ArchivePlayer;

    static constexpr uint32_t kPageSize = 0x1000;
    using Page = std::array<uint8_t, kPageSize>;

    const ArchivePlayer* owner_ = nullptr;
    std::vector<std::shared_ptr<const Page>> pages_;
    std::optional<snd::Driver> driver_;
    std::optional<SoundUnit> unit_;
    std::optional<sdat::SoundHeap> heap_;
    uint64_t clock_ = 0;
    std::vector<snd::CommandList> pending_;
    std::vector<int16_t> channel_tracks_;
    std::vector<int16_t> noted_tracks_;
    std::optional<EffectState> effect_;
    OutputMode output_mode_ = OutputMode::kNone;
    OutputHistory history_ = {};
    uint8_t alarm_ids_ = 0;
};

} // namespace ntdlib::ntr
