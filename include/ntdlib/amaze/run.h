// SPDX-License-Identifier: MIT

// A run of a game's code that plays one music number on ntr::Machine, and the commands that the game's driver sends to
// the ARM7's sound driver in each tick.
//
// The run boots the image of PlayImage. Its ARM9 binary is decompressed, its save set-up returns at once, and a stub
// takes the place of the main loop's first routine. A boot without a backup memory then reaches the main loop with the
// options' bytes still 0, which would mute the music. The stub therefore sets the two options as the sound set-up does,
// with the bytes of the game's defaults, which it loads from the game's table. Then it plays the music number from the
// section of its data words and sets player 0's volume to the level word with no fade. The VBlank interrupt stays
// masked from before play to after the volume call. play locks the sound, and the unlock at its end runs the ticks of
// each VBlank in the lock, at full volume. With the mask, no VBlank falls in the lock, and the first tick has the
// level. The stub then clears the VBlank's flag, unmasks the interrupt and waits for each VBlank with
// OS_WaitVBlankIntr. The VBlank interrupt runs the player's ticks, as in the game.
//
// The run hooks three routines (ntr/routine_hooks.h): the SDK's queue of a command, the tick of a player and the sound
// work of the VBlank. A tick of player 0 starts a Tick. Each command that the game queues joins the open tick, with
// the id and the four arguments that the game passes to the queue. The next tick or the next VBlank's sound work closes
// it. A tempo above 150 runs two ticks in one VBlank. A command that the game queues while no tick is open, such as a
// command of the play routine, joins the next tick's `before`. A command that the game's main thread queues between a
// tick and the next VBlank, such as a sound effect's, joins the tick. The stub queues none. The run takes the shared
// work's address from the lists that the ARM9 sends to the ARM7, and each Tick contains the shared work's bits of the
// channels that sound at its start.

#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "ntdlib/amaze/game.h"
#include "ntdlib/ntr/code.h"
#include "ntdlib/ntr/machine.h"
#include "ntdlib/ntr/rom.h"
#include "ntdlib/ntr/routine_hooks.h"
#include "ntdlib/ntr/snd/driver.h"
#include "ntdlib/ntr/sound.h"

namespace ntdlib::amaze
{

// The stub's data words: the music number, the section (kTableSection for the music table's) and the player volume,
// 0 to 128.
struct StubWords
{
    friend bool operator==(const StubWords&, const StubWords&) = default;

    uint32_t number = 0;
    uint32_t section = kTableSection;
    uint32_t level = kFullVolume;
};

// The stub's code at the loop routine's address, with its data words at the end, and the words' addresses.
struct Stub
{
    std::vector<uint8_t> code;
    uint32_t number_word = 0;
    uint32_t section_word = 0;
    uint32_t level_word = 0;
};

// The stub of `game` with `words`. `sdk` gives OS_WaitVBlankIntr. Throws std::length_error when the stub doesn't fit
// in the loop routine's bytes.
Stub StubOf(const Game& game, const SdkRoutines& sdk, const StubWords& words = {});

// The patches of `arm9`, the ARM9 binary of `game` decompressed, that the run's image contains: the save set-up's
// first word becomes bx lr, and the stub with `sdk` and `words` takes the loop routine's words. Each patch expects the
// game's word.
std::vector<ntr::GamePatch> PlayPatches(const ntr::LoadedCode& arm9, const Game& game, const SdkRoutines& sdk,
                                        const StubWords& words = {});

// The image that a run boots: `rom` with its ARM9 binary decompressed and patched (PlayPatches with `words`), and every
// file kept whole (ntr::PatchedImage). Throws xsflib::FormatError when the search for the SDK's routines fails
// (SdkRoutinesOf).
std::vector<uint8_t> PlayImage(const ntr::Rom& rom, const Game& game, const StubWords& words = {});

// The place of the player in the song at the start of a tick, as the player's record contains it: what decides how the
// song plays on from there. The player's counter of VBlanks against the tempo is left out: its phase differs from one
// pass of a loop to the next.
struct Place
{
    friend auto operator<=>(const Place&, const Place&) = default;

    uint8_t order = 0;      // the position in the orders
    uint16_t rows_left = 0; // the rows of the pattern after the current row
    uint8_t tick = 0;       // the ticks left in the row
    uint8_t row_delay = 0;  // the rows of a pattern delay that are left
    uint8_t tick_delay = 0; // the ticks of a fine pattern delay (S6x) that are left
    uint8_t speed = 0;
    uint8_t tempo = 0;
    uint8_t global_volume = 0;
    uint8_t break_row = 0;  // the row at which the next pattern starts (Cxx, SBx)
    uint8_t next_order = 0; // the order that comes next (Bxx, SBx)

    // The pattern loop (SBx) of each channel: its row and the passes left, two bytes a channel.
    std::vector<uint8_t> loops;
};

// The offsets of the player's record that a Place reads, and the record's other fields that a run reads.
constexpr uint32_t kPlayerRowsLeft = 0x1E;
constexpr uint32_t kPlayerChannelCount = 0x24;
constexpr uint32_t kPlayerState = 0x25;
constexpr uint32_t kPlayerTick = 0x27;
constexpr uint32_t kPlayerOrder = 0x28;
constexpr uint32_t kPlayerGlobalVolume = 0x2A;
constexpr uint32_t kPlayerTempo = 0x2B;
constexpr uint32_t kPlayerSpeed = 0x2C;
constexpr uint32_t kPlayerBreakRow = 0x32;
constexpr uint32_t kPlayerNextOrder = 0x33;
constexpr uint32_t kPlayerRowDelay = 0x34;
constexpr uint32_t kPlayerTickDelay = 0x35;
constexpr uint32_t kPlayerVolume = 0x36;
constexpr uint32_t kPlayerChannels = 0x3C;
constexpr uint32_t kChannelRecordBytes = 36;
constexpr uint32_t kChannelLoopRow = 9;
constexpr uint32_t kChannelLoopCount = 0xA;

// The state of a player that plays.
constexpr uint8_t kPlaying = 1;

// A player ticks every kTickUnits / tempo VBlanks.
constexpr int kTickUnits = 150;

// One tick of player 0.
struct Tick
{
    std::vector<ntr::snd::Command> before;   // queued since the last tick closed
    std::vector<ntr::snd::Command> commands; // queued in the tick
    uint64_t sound_work = 0;                 // the entries of the sound work before the tick (Run::SoundWorks)
    uint64_t clock = 0;                      // the system clock at the tick's start (ntr::Machine::Clock)
    uint8_t volume = 0;                      // the player volume at the tick's start
    uint16_t sounding = 0; // the channels that sound at the tick's start, as the shared work shows them to the ARM9
    Place place;
};

class Run
{
public:
    // Boots `image`, an image of PlayImage for `game`, with `backup` in the card, and sets the stub's words to
    // `words`. Without `words`, the run boots `image` as it is, and the game's code starts its music. `image` has to
    // outlive the run. With `keep_output`, the run keeps the machine's output (Output()). Throws std::invalid_argument
    // when `words` are set and the image's loop routine isn't the stub, and xsflib::FormatError when the search for the
    // SDK's routines fails.
    Run(const ntr::Rom& image, const Game& game, const std::optional<StubWords>& words,
        const ntr::BackupMemory& backup = {}, bool keep_output = false);
    Run(const Run&) = delete;
    Run& operator=(const Run&) = delete;
    ~Run();

    // Runs the game until a tick of player 0 closes, and returns it. Nothing while the piece has ended: after a piece
    // started, player 0's entry in the table of players has gone back to 0, or the record's state is no longer
    // kPlaying. Nothing too when the entries of the sound work (SoundWorks) reach `until_sound_work` first (CutOff).
    // Throws std::runtime_error when the machine stops on a fault.
    std::optional<Tick> Next(uint64_t until_sound_work);

    // Whether the piece has ended, and no piece has started since.
    bool Ended() const;

    // Whether the last Next stopped at its limit of the sound work's entries.
    bool CutOff() const;

    // The entries of the VBlank's sound work (Game::vblank_sound) since the boot. The game's VBlank handler runs the
    // sound work once a VBlank, from a few frames after the boot on. In the stub's runs of USA's second release, the
    // count lags the frames of the system clock by 4.8 to 5.7 frames. The difference of two counts is the VBlanks
    // between them.
    uint64_t SoundWorks() const;

    // The machine's output since the boot, with `keep_output`. Empty without it.
    const std::vector<ntr::SoundOutput>& Output() const;

    ntr::Machine& Machine();

    // Hooks the ARM routine at `address`, whose first instruction is `push` (ntr::RoutineHooks), and calls `on_call`
    // with r0 to r3 at each of its calls. For the checks of a run.
    void Hook(uint32_t address, uint32_t push, std::function<void(const std::array<uint32_t, 4>& args)> on_call);

    // Called with each list of commands that the ARM9 sends to the ARM7 (ntr::snd::SoundCommands), as it sends it.
    std::function<void(const ntr::snd::CommandList&)> on_list;

private:
    bool OnSwi(arm::Cpu& cpu, uint32_t comment);
    void OpenTick();
    void CloseTick();
    uint32_t Record() const;
    uint16_t Sounding() const;

    const Game& game_;
    std::unique_ptr<ntr::Machine> machine_;
    ntr::RoutineHooks hooks_;
    std::size_t queue_hook_ = 0;
    std::size_t tick_hook_ = 0;
    std::size_t vblank_hook_ = 0;
    std::vector<std::function<void(const std::array<uint32_t, 4>&)>> on_calls_; // of the hooks after vblank_hook_
    bool keep_output_ = false;
    std::vector<ntr::SoundOutput> output_;

    std::optional<Tick> open_;
    std::deque<Tick> closed_;
    std::vector<ntr::snd::Command> before_;
    uint64_t sound_works_ = 0;
    uint32_t shared_work_ = 0; // from the lists at the FIFO
    bool started_ = false;
    bool ended_ = false;
    bool cut_off_ = false;
};

} // namespace ntdlib::amaze
