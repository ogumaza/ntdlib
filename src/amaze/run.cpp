// SPDX-License-Identifier: MIT

#include "ntdlib/amaze/run.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

#include "xsflib/binary.h"

#include "ntdlib/amaze/game.h"
#include "ntdlib/arm/assembler.h"
#include "ntdlib/arm/cpu.h"
#include "ntdlib/ntr/code.h"
#include "ntdlib/ntr/compact_image.h"
#include "ntdlib/ntr/machine.h"
#include "ntdlib/ntr/main_memory.h"
#include "ntdlib/ntr/rom.h"
#include "ntdlib/ntr/snd/driver.h"
#include "ntdlib/ntr/sound.h"

namespace ntdlib::amaze
{

namespace
{

constexpr int kIe = 4;       // the stub's register of IE's address
constexpr int kWords = 5;    // the stub's register of its data words' address
constexpr int kDefaults = 6; // the stub's register of the option defaults' address
constexpr int kR12 = 12;
constexpr int kSp = 13;
constexpr uint32_t kReturn = 0xE12FFF1E; // bx lr
constexpr uint32_t kStubWords = 3;       // the stub's data words, at its end
constexpr uint32_t kInterruptEnable = 0x04000210; // IE
constexpr uint32_t kInterruptFlags = 0x04000214;  // IF: a 1 written clears the flag
constexpr uint32_t kVBlankInterrupt = 1;

// The stub's code with `words`, at the loop routine's address.
std::vector<uint8_t> StubCode(const Game& game, const SdkRoutines& sdk, const StubWords& words, uint32_t& data)
{
    arm::ArmAssembler a(game.loop_routine.address);
    const int words_label = a.NewLabel();
    const auto call = [&a](uint32_t routine)
    {
        a.LoadConstant(kR12, routine);
        a.CallRegister(kR12);
    };

    // r4 to r6 keep IE's address, the data words and the option defaults across the calls: the game's routines
    // preserve them, and the stub never returns to the loop.
    a.LoadConstant(kIe, kInterruptEnable);
    a.LoadAddress(kWords, words_label);
    a.LoadConstant(kDefaults, game.option_defaults);

    // The options, as the sound set-up sets them from the bytes that the save set-up copies.
    a.Ldrb(0, kDefaults, kEffectsOptionByte);
    call(game.effects_option.address);
    a.Ldrb(0, kDefaults, kMusicOptionByte);
    call(game.music_option.address);

    // play(number, section), then volume(0, kKeepVolume, level, 0): play starts the song at kFullVolume, and volume
    // returns at once while player 0 plays nothing. The VBlank interrupt stays masked in IE from before play to after
    // volume. play locks the sound, and the sound work of a VBlank in the lock runs its ticks at the unlock, before
    // the volume call. The VBlank's flag in IF is then cleared, and the VBlank's bit of IE is set again, with the other
    // bits as play and volume left them. The first tick runs at the next VBlank, at the level.
    a.Ldr(0, kIe);
    a.Orr(0, 0, kVBlankInterrupt);
    a.Sub(0, 0, kVBlankInterrupt);
    a.Str(0, kIe);
    a.Ldr(0, kWords, 0);
    a.Ldr(1, kWords, 4);
    call(game.play.address);
    a.Mov(0, 0);
    a.Mov(1, kKeepVolume);
    a.Ldr(2, kWords, 8);
    a.Mov(3, 0);
    call(game.volume.address);
    a.Mov(0, kVBlankInterrupt);
    a.Str(0, kIe, kInterruptFlags - kInterruptEnable);
    a.Ldr(0, kIe);
    a.Orr(0, 0, kVBlankInterrupt);
    a.Str(0, kIe);

    const int loop = a.NewLabel();
    a.Bind(loop);
    call(sdk.wait);
    a.B(loop);
    a.Pool();

    a.Bind(words_label);
    a.Word(words.number);
    a.Word(words.section);
    a.Word(words.level);
    data = a.Address(words_label);

    return a.Finish();
}

Place PlaceOf(std::span<const uint8_t> memory, uint32_t record)
{
    Place place{
        .order = ntr::MainMemoryByte(memory, record + kPlayerOrder),
        .rows_left = ntr::MainMemoryHalf(memory, record + kPlayerRowsLeft),
        .tick = ntr::MainMemoryByte(memory, record + kPlayerTick),
        .row_delay = ntr::MainMemoryByte(memory, record + kPlayerRowDelay),
        .tick_delay = ntr::MainMemoryByte(memory, record + kPlayerTickDelay),
        .speed = ntr::MainMemoryByte(memory, record + kPlayerSpeed),
        .tempo = ntr::MainMemoryByte(memory, record + kPlayerTempo),
        .global_volume = ntr::MainMemoryByte(memory, record + kPlayerGlobalVolume),
        .break_row = ntr::MainMemoryByte(memory, record + kPlayerBreakRow),
        .next_order = ntr::MainMemoryByte(memory, record + kPlayerNextOrder),
    };
    const uint8_t channels = ntr::MainMemoryByte(memory, record + kPlayerChannelCount);
    for (uint32_t channel = 0; channel < channels; channel++)
    {
        const uint32_t at = record + kPlayerChannels + channel * kChannelRecordBytes;
        place.loops.push_back(ntr::MainMemoryByte(memory, at + kChannelLoopRow));
        place.loops.push_back(ntr::MainMemoryByte(memory, at + kChannelLoopCount));
    }

    return place;
}

} // namespace

Stub StubOf(const Game& game, const SdkRoutines& sdk, const StubWords& words)
{
    Stub stub;
    uint32_t data = 0;
    stub.code = StubCode(game, sdk, words, data);
    if (stub.code.size() > game.loop_routine_size)
    {
        throw std::length_error("the stub doesn't fit in the loop routine");
    }

    stub.number_word = data;
    stub.section_word = data + 4;
    stub.level_word = data + 8;

    return stub;
}

std::vector<ntr::GamePatch> PlayPatches(const ntr::LoadedCode& arm9, const Game& game, const SdkRoutines& sdk,
                                        const StubWords& words)
{
    const auto patch = [&arm9](uint32_t address, uint32_t value)
    {
        const std::optional<uint32_t> expected = ntr::WordAt(arm9, address);
        if (!expected)
        {
            throw xsflib::FormatError("a patched word is outside the ARM9 binary");
        }

        return ntr::GamePatch{.address = address, .expected = *expected, .value = value};
    };

    std::vector<ntr::GamePatch> patches = {patch(game.save_setup.address, kReturn)};
    const Stub stub = StubOf(game, sdk, words);
    for (std::size_t i = 0; i < stub.code.size(); i += 4)
    {
        const auto address = static_cast<uint32_t>(game.loop_routine.address + i);
        patches.push_back(patch(address, xsflib::LoadLe32(&stub.code[i])));
    }

    return patches;
}

std::vector<uint8_t> PlayImage(const ntr::Rom& rom, const Game& game, const StubWords& words)
{
    const ntr::LoadedCode arm9 = ntr::Arm9Code(rom);
    const SdkRoutines sdk = SdkRoutinesOf(arm9, rom.Header().arm9.entry);

    return ntr::PatchedImage(rom, PlayPatches(arm9, game, sdk, words));
}

Run::Run(const ntr::Rom& image, const Game& game, const std::optional<StubWords>& words,
         const ntr::BackupMemory& backup, bool keep_output)
    : game_(game), keep_output_(keep_output)
{
    const ntr::LoadedCode arm9 = ntr::Arm9Code(image);
    const SdkRoutines sdk = SdkRoutinesOf(arm9, image.Header().arm9.entry);
    std::optional<Stub> stub;
    if (words)
    {
        stub = StubOf(game, sdk, *words);
        const std::size_t code_bytes = stub->code.size() - 4 * kStubWords;
        for (std::size_t i = 0; i < code_bytes; i += 4)
        {
            if (ntr::WordAt(arm9, static_cast<uint32_t>(game.loop_routine.address + i)) !=
                xsflib::LoadLe32(&stub->code[i]))
            {
                throw std::invalid_argument("the image's loop routine isn't the stub");
            }
        }
    }

    machine_ = std::make_unique<ntr::Machine>(image, backup);
    const std::span<uint8_t> memory = machine_->MainMemory();
    if (stub)
    {
        xsflib::StoreLe32(&memory[stub->number_word - ntr::kMainMemory], words->number);
        xsflib::StoreLe32(&memory[stub->section_word - ntr::kMainMemory], words->section);
        xsflib::StoreLe32(&memory[stub->level_word - ntr::kMainMemory], words->level);
    }

    const std::optional<uint32_t> queue_push = ntr::WordAt(arm9, sdk.queue);
    if (!queue_push)
    {
        throw xsflib::FormatError("the queue of commands is outside the ARM9 binary");
    }

    queue_hook_ = hooks_.Add(sdk.queue, *queue_push);
    tick_hook_ = hooks_.Add(game.tick.address, game.tick.words[0]);
    vblank_hook_ = hooks_.Add(game.vblank_sound.address, game.vblank_sound.words[0]);

    machine_->on_arm9_swi = [this](arm::Cpu& cpu, uint32_t comment)
    {
        return OnSwi(cpu, comment);
    };
    machine_->on_fifo_word = [this](bool to_arm7, uint32_t word)
    {
        if (!to_arm7)
        {
            return;
        }

        const std::optional<ntr::snd::CommandList> list = ntr::snd::SoundCommands(machine_->MainMemory(), word);
        if (!list)
        {
            return;
        }

        for (const ntr::snd::Command& command : *list)
        {
            if (command.id == ntr::snd::CommandId::kSetSharedWork)
            {
                shared_work_ = command.args[0];
            }
        }

        if (on_list)
        {
            on_list(*list);
        }
    };
}

Run::~Run() = default;

std::optional<Tick> Run::Next(uint64_t until_sound_work)
{
    cut_off_ = false;
    std::vector<ntr::SoundOutput> out;
    while (closed_.empty())
    {
        if (ended_)
        {
            return std::nullopt;
        }

        if (sound_works_ >= until_sound_work)
        {
            cut_off_ = true;
            return std::nullopt;
        }

        // The hooks go in once the boot has put the ARM9 binary in place.
        hooks_.Apply(*machine_);
        machine_->Run(machine_->Clock() + ntr::kFrameCycles, keep_output_ ? output_ : out);
        out.clear();
    }

    Tick tick = std::move(closed_.front());
    closed_.pop_front();

    return tick;
}

bool Run::Ended() const
{
    return ended_ && closed_.empty();
}

bool Run::CutOff() const
{
    return cut_off_;
}

uint64_t Run::SoundWorks() const
{
    return sound_works_;
}

const std::vector<ntr::SoundOutput>& Run::Output() const
{
    return output_;
}

ntr::Machine& Run::Machine()
{
    return *machine_;
}

void Run::Hook(uint32_t address, uint32_t push, std::function<void(const std::array<uint32_t, 4>& args)> on_call)
{
    hooks_.Add(address, push);
    on_calls_.push_back(std::move(on_call));
}

uint16_t Run::Sounding() const
{
    const std::span<const uint8_t> memory = machine_->MainMemory();
    const uint32_t status = shared_work_ + ntr::snd::kChannelStatus;
    if (shared_work_ == 0 || !ntr::InMainMemory(memory, status, 2))
    {
        return 0;
    }

    return ntr::MainMemoryHalf(memory, status);
}

uint32_t Run::Record() const
{
    return ntr::MainMemoryWord(machine_->MainMemory(), game_.players);
}

bool Run::OnSwi(arm::Cpu& cpu, uint32_t comment)
{
    const std::array<uint32_t, 4> args = {cpu.Reg(0), cpu.Reg(1), cpu.Reg(2), cpu.Reg(3)};
    const uint32_t sp = cpu.Reg(kSp);
    const std::optional<std::size_t> hook = hooks_.Enter(cpu, comment);
    if (!hook)
    {
        return false;
    }

    const std::span<const uint8_t> memory = machine_->MainMemory();
    if (*hook == queue_hook_)
    {
        // queue(id, a0, a1, a2, a3), with a3 on the stack, in the data TCM.
        const ntr::snd::Command command{.id = static_cast<ntr::snd::CommandId>(args[0]),
                                        .args = {args[1], args[2], args[3], cpu.Load(sp, 4)}};
        (open_ ? open_->commands : before_).push_back(command);
    }
    else if (*hook == tick_hook_)
    {
        CloseTick();
        const uint32_t record = Record();
        if (args[0] == 0 && record != 0 && ntr::MainMemoryByte(memory, record + kPlayerState) == kPlaying)
        {
            OpenTick();
        }
    }
    else if (*hook == vblank_hook_)
    {
        CloseTick();
        sound_works_++;
        // A piece that ends at a marker or at the orders' end without a loop leaves its record in the table, with the
        // state 0. The stop of the music clears the table's entry.
        const uint32_t record = Record();
        const bool playing = record != 0 && ntr::MainMemoryByte(memory, record + kPlayerState) == kPlaying;
        started_ = started_ || playing;
        ended_ = started_ && !playing;
    }
    else
    {
        on_calls_[*hook - vblank_hook_ - 1](args);
    }

    return true;
}

void Run::OpenTick()
{
    const uint32_t record = Record();
    const std::span<const uint8_t> memory = machine_->MainMemory();
    open_ = Tick{.before = std::exchange(before_, {}),
                 .sound_work = sound_works_,
                 .clock = machine_->Clock(),
                 .volume = ntr::MainMemoryByte(memory, record + kPlayerVolume),
                 .sounding = Sounding(),
                 .place = PlaceOf(memory, record)};
}

void Run::CloseTick()
{
    if (open_)
    {
        closed_.push_back(std::move(*open_));
        open_.reset();
    }
}

} // namespace ntdlib::amaze
