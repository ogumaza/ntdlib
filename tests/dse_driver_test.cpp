// SPDX-License-Identifier: MIT

// A test of the model of DSE's driver (ntdlib/dse/driver.h). The test builds a song, its bank and a main bank that
// holds the bank's samples, plays the song on the model, and compares each tick's commands with those that the
// driver's code sends for the same files. dse_driver_test_lists.h holds a hash of the commands of each block of
// kBlockTicks ticks, and the channels' status that the driver read at each tick. Both come from the driver's code in
// Pokémon Mystery Dungeon: Explorers of Sky's ARM9 binary (North America). The game's code played the three files in
// place of the files of its first song, on ntdlib's ARM interpreter, with the game's ARM7 driver on Arm7System.
// dse_driver_test_earlier.h holds the same for a song with one more track, on the earlier build of the driver. It
// comes from Explorers of Time's ARM9 binary (North America), played the same way.
//
//     ntdlib_dse_driver_test [--write FOLDER]
//
// With --write, the test writes its files into FOLDER in place of the checks: song.smd, bank.swd, main.swd,
// effects.sed and song_earlier.smd, the song of the test of the earlier build.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "xsflib/bytes.h"
#include "xsflib/known_bugs.h"
#include "xsflib/testing/check.h"
#include "xsflib/testing/write_mode.h"
#include "xsflib/text.h"

#include "dse_driver_test_earlier.h"
#include "dse_driver_test_effects.h"
#include "dse_driver_test_lists.h"
#include "ntdlib/dse/driver.h"
#include "ntdlib/dse/formats.h"
#include "ntdlib/dse/known_bugs.h"
#include "ntdlib/ntr/code.h"
#include "ntdlib/ntr/snd/driver.h"
#include "ntdlib/testing/dse_files.h"
#include "ntdlib/testing/dse_song_files.h"
#include "ntdlib/testing/fnv1a.h"

namespace
{

namespace dse_files = ntdlib::testing::dse_files;
namespace dse_song_files = ntdlib::testing::dse_song_files;
namespace dse = ntdlib::dse;
namespace snd = ntdlib::ntr::snd;
using dse_files::Bytes;
using dse_files::HeaderStart;
using dse_files::SequenceInfoBytes;
using dse_song_files::BankFile;
using dse_song_files::Effect;
using dse_song_files::Join;
using dse_song_files::kBankId;
using dse_song_files::MainBankFile;
using dse_song_files::Note;
using dse_song_files::SongFile;
using xsflib::testing::ErrorOf;

// The address at which the game's code placed the bank's samples.
constexpr uint32_t kSamples = 0x022D0040;

// The id of the test's bank of sound effects.
constexpr uint16_t kEffectsId = 1;

// The sound effects. Slot 0 is empty. Effect 1 ends. Effect 2 plays two tracks for ever. Effect 3 plays for ever, two
// instances at most. Effect 4 plays for ever, one instance at most, and refuses another. Effects 5 and 6 are of group
// 1. Group 1 plays one instance at most: effect 5 stops the oldest, and effect 6 refuses itself. Effects 7 and 8 play
// for ever at priorities 8 and 15. Effect 9 has five tracks, more than a sequence of the pool holds. Effect 10 plays
// the PSG and the noise for ever. Effect 11 plays notes with a change of tempo and ends. Effects 12 and 13 play for
// ever in group 2. Group 2 plays three instances at most for effect 12 and one for effect 13. Each stops the oldest.
// Effect 14's settings give two tracks, and it has one. Effect 15 ends, and any number of its instances play. With 16
// slots, the table fills its 32 bytes, and the slot past it holds the first effect's settings.
std::vector<std::optional<Effect>> Effects()
{
    const Bytes select = {0xA9, 0x7F, 0xAA, 0x00};
    const auto looped = [&select](uint8_t number, uint8_t channel, uint8_t program, int key)
    {
        return Join({{number, channel, 0, 0},
                     select,
                     {0xAC, program, 0xE0, 0x70, 0xE8, 0x40, 0x99},
                     Note(0x60, key, 0, 0x18, 1),
                     {0x92, 0x18},
                     Note(0x50, key + 4, 0),
                     {0x92, 0x30, 0x98}});
    };
    const auto short_track = [&select](uint8_t number, uint8_t channel, int key)
    {
        return Join({{number, channel, 0, 0},
                     select,
                     {0xAC, 0x00, 0xE0, 0x7F, 0xE8, 0x40},
                     Note(0x7F, key, 0, 0x18, 1),
                     {0x92, 0x18, 0x98}});
    };
    return {
        std::nullopt,
        Effect{.tracks = {Join({{1, 0, 0, 0},
                                select,
                                {0xAC, 0x00, 0xE0, 0x7F, 0xE8, 0x40},
                                Note(0x60, 0, 0, 0x18, 1),
                                {0x92, 0x18},
                                Note(0x60, 4, 0),
                                {0x92, 0x18, 0x98}})}},
        Effect{.tracks = {looped(1, 0, 0, 2), looped(2, 1, 1, 5)}},
        Effect{.tracks = {looped(1, 0, 0, 7)}, .most = 2},
        Effect{.tracks = {looped(1, 0, 1, 9)}, .refuse = 1, .most = 1},
        Effect{.tracks = {looped(1, 0, 0, 11)}, .group = 1, .most = 1},
        Effect{.tracks = {looped(1, 0, 0, 1)}, .refuse = 1, .group = 1, .most = 1},
        Effect{.tracks = {looped(1, 0, 0, 3)}, .priority = 8},
        Effect{.tracks = {looped(1, 0, 1, 6)}, .priority = 15},
        Effect{.tracks = {short_track(1, 0, 0), short_track(2, 1, 2), short_track(3, 2, 4), short_track(4, 3, 5),
                          short_track(5, 3, 7)}},
        Effect{.tracks = {Join({{1, 0, 0, 0},
                                select,
                                {0xAC, 0x02, 0xE0, 0x60, 0xE8, 0x40, 0x99},
                                Note(0x60, 0, 0, 0x18, 1),
                                {0x92, 0x18},
                                Note(0x60, 0, 1),
                                {0x92, 0x18, 0xA0, 0x04, 0x98}})}},
        Effect{.tracks = {Join({{1, 0, 0, 0},
                                select,
                                {0xAC, 0x01, 0xE0, 0x7F, 0xE8, 0x40, 0xA4, 0x78},
                                Note(0x60, 0, 0, 0x18, 1),
                                {0x92, 0x18, 0xA4, 0xB4},
                                Note(0x60, 7, 0),
                                {0x92, 0x18},
                                Note(0x60, 4, 0),
                                {0x92, 0x30, 0x98}})}},
        Effect{.tracks = {looped(1, 0, 0, 8)}, .group = 2, .most = 3},
        Effect{.tracks = {looped(1, 0, 1, 10)}, .group = 2, .most = 1},
        Effect{.tracks = {short_track(1, 0, 12)}, .slots = 2},
        Effect{.tracks = {short_track(1, 0, 14)}, .most = 0},
    };
}

Bytes EffectsFile(const std::vector<std::optional<Effect>>& effects = Effects())
{
    return dse_song_files::EffectsFile(effects, kEffectsId);
}

// The song's tracks and a sixth, for the earlier build. It plays a key again while the key's first note sounds, and
// a note of length 0. It changes the octave inside a repeat, slides the volume and the pan in 0 ticks, and sets a
// volume above 127. It changes the program after the bend range, sets the LFO level, fades the song in a time of
// less than 256 ms, and holds a note past its end with the damper.
std::vector<Bytes> EarlierTracks()
{
    std::vector<Bytes> tracks = dse_song_files::Tracks();
    tracks.push_back(Join({{5, 5, 0, 0},
                           {0xA9, 0x7F, 0xAA, 0x00},
                           {0xAC, 0x00, 0xE0, 0xC8, 0xE8, 0x40, 0xDB, 0x0C, 0xAC, 0x00, 0xD7, 0x10, 0x00, 0xA0, 0x04},
                           Note(0x60, 0, 0, 0x30, 1),
                           {0x92, 0x0C},
                           Note(0x60, 0, 0, 0x0C, 1),
                           {0x92, 0x30, 0x9C, 0x03, 0xA1, 0x01},
                           Note(0x50, 0, 0, 0x08, 1),
                           {0x92, 0x08, 0x9D, 0xA0, 0x04},
                           Note(0x60, 4, 0, 0x00, 1),
                           {0x92, 0x18, 0xE2, 0x00, 0x00, 0x50, 0xEA, 0x00, 0x00, 0x20, 0xBE, 0x20},
                           {0x92, 0x18, 0xAF, 0x50, 0x00, 0x60, 0xBF, 0x7F},
                           Note(0x60, 7, 0, 0x0C, 1),
                           {0x92, 0x30, 0xBF, 0x00, 0x92, 0x60, 0x98}}));
    return tracks;
}

void TestFilesRead()
{
    const dse::Song song = dse::Song::Parse(SongFile());
    XSFLIB_CHECK(song.tracks.size() == 5);
    XSFLIB_CHECK(song.Write() == SongFile());
    const dse::WaveBank bank = dse::WaveBank::Parse(BankFile());
    XSFLIB_CHECK(bank.waves.size() == 6 && bank.instruments && bank.instruments->programs.size() == 128);
    XSFLIB_CHECK(bank.Write() == BankFile());
    const dse::WaveBank main_bank = dse::WaveBank::Parse(MainBankFile());
    XSFLIB_CHECK(main_bank.samples && main_bank.samples->size() == 0x400);
    XSFLIB_CHECK(main_bank.Write() == MainBankFile());
    const dse::SoundEffects effects = dse::SoundEffects::Parse(EffectsFile());
    XSFLIB_CHECK(effects.sequences.size() == 16 && !effects.sequences[0] && effects.sequences[9] &&
                 effects.sequences[9]->tracks.size() == 5);
    XSFLIB_CHECK(effects.Write() == EffectsFile());
}

// The waves that the main bank holds take (loop start + loop length) * 4 bytes each, in the order of the bank's slots.
// Wave 5 takes no room, and starts where wave 2 ends. The driver refuses a second bank with the same id.
void TestPlaceWaves()
{
    const dse::WaveBank bank = dse::WaveBank::Parse(BankFile());
    const dse::WaveBank main_bank = dse::WaveBank::Parse(MainBankFile());
    dse::Driver driver;
    const std::optional<uint16_t> id = driver.AddBank(bank, 0);
    XSFLIB_CHECK(id == kBankId);
    XSFLIB_CHECK(!driver.AddBank(bank, 0));
    XSFLIB_CHECK(driver.PlaceWaves(kBankId, main_bank, kSamples) == (64 + 32 + 32) * 4);
}

// Without a song, every view of the followed sequence is empty.
void TestViewsWithoutSong()
{
    const dse::Driver driver;
    XSFLIB_CHECK(!driver.SequencePlays() && driver.SequenceTick() == 0 && driver.ChannelCount() == 0 &&
                 driver.TrackCount() == 0);
    XSFLIB_CHECK(driver.GetChannel(0) == dse::ChannelView{});
}

// Plays `driver` for each block of `hashes`, and checks each block's hash of the model's commands against the game's.
// Each tick takes the channels' status of `status`, and `act` runs before each tick with the tick's number.
template <std::size_t kBlocks, typename StatusChange, std::size_t kChanges, typename Act>
void CheckBlocks(dse::Driver& driver, const uint64_t (&hashes)[kBlocks], const StatusChange (&status)[kChanges],
                 int block_ticks, const Act& act)
{
    std::size_t change = 0;
    uint16_t now = 0;
    for (std::size_t block = 0; block < kBlocks; block++)
    {
        ntdlib::testing::Fnv1a hash;
        for (int i = 0; i < block_ticks; i++)
        {
            const int tick = static_cast<int>(block) * block_ticks + i;
            while (change < kChanges && status[change].tick <= tick)
            {
                now = status[change++].status;
            }
            act(tick);
            dse_files::MixTick(hash, i, driver.Tick(now));
        }
        const std::size_t first = block * static_cast<std::size_t>(block_ticks);
        if (!xsflib::testing::Check(
                hash.Value() == hashes[block],
                "the commands of ticks " + std::to_string(first) + " to " + std::to_string(first + block_ticks - 1)))
        {
            break;
        }
    }
}

// Each block's hash of the model's commands matches the game's.
void TestSong()
{
    const dse::Song song = dse::Song::Parse(SongFile());
    const dse::WaveBank bank = dse::WaveBank::Parse(BankFile());
    const dse::WaveBank main_bank = dse::WaveBank::Parse(MainBankFile());
    dse::Driver driver;
    driver.AddBank(bank, 0);
    driver.PlaceWaves(kBankId, main_bank, kSamples);
    driver.PlaySong(song);
    CheckBlocks(driver, dse_driver_test::kBlockHashes, dse_driver_test::kStatus, dse_driver_test::kBlockTicks,
                [](int) {});
    XSFLIB_CHECK(driver.Playing());
}

// The song with the earlier build's track on the earlier build. Each block's hash of the model's commands matches the
// game's, from Pokémon Mystery Dungeon: Explorers of Time's ARM9 binary (North America).
void TestEarlierSong()
{
    const dse::Song song = dse::Song::Parse(SongFile(EarlierTracks()));
    const dse::WaveBank bank = dse::WaveBank::Parse(BankFile());
    const dse::WaveBank main_bank = dse::WaveBank::Parse(MainBankFile());
    dse::Driver driver(dse::Build::kEarlier);
    driver.AddBank(bank, 0);
    driver.PlaceWaves(kBankId, main_bank, kSamples);
    driver.PlaySong(song);
    CheckBlocks(driver, dse_driver_test_earlier::kBlockHashes, dse_driver_test_earlier::kStatus,
                dse_driver_test_earlier::kBlockTicks, [](int) {});
}

// A voice's release_ticks while the song plays: the ticks of a whole release while the voice sounds, then the rest of
// its release, a tick less in each tick, down to 0. The envelope steps once in the tick in which the voice releases.
void TestReleaseTicks()
{
    const dse::Song song = dse::Song::Parse(SongFile());
    const dse::WaveBank bank = dse::WaveBank::Parse(BankFile());
    const dse::WaveBank main_bank = dse::WaveBank::Parse(MainBankFile());
    dse::Driver driver;
    driver.AddBank(bank, 0);
    driver.PlaceWaves(kBankId, main_bank, kSamples);
    driver.PlaySong(song);

    std::vector<dse::VoiceView> last(dse::Driver::kVoices);
    int releases = 0;
    int steps = 0;
    bool right = true;
    CheckBlocks(driver, dse_driver_test::kBlockHashes, dse_driver_test::kStatus, dse_driver_test::kBlockTicks,
                [&](int)
                {
                    for (int i = 0; i < dse::Driver::kVoices; i++)
                    {
                        const dse::VoiceView view = driver.GetVoice(i);
                        const dse::VoiceView& before = last[static_cast<std::size_t>(i)];
                        if (view.allocated && before.allocated && view.note == before.note && view.releasing &&
                            before.release_ticks)
                        {
                            const int32_t was = *before.release_ticks;
                            if (!before.releasing)
                            {
                                releases++;
                                right = right && view.release_ticks && *view.release_ticks == was - 1;
                            }
                            else
                            {
                                steps++;
                                right = right && view.release_ticks && *view.release_ticks == std::max(was - 1, 0);
                            }
                        }
                        last[static_cast<std::size_t>(i)] = view;
                    }
                });
    XSFLIB_CHECK(right && releases > 0 && steps > releases);
}

// Runs the actions of dse_driver_test_effects.h from `next` up to `tick`, and adds each effect that the driver refuses
// to `refused`, with the tick.
void RunActions(dse::Driver& driver, int tick, std::size_t& next, std::vector<std::pair<int, int>>& refused)
{
    namespace data = dse_driver_test_effects;
    for (; next < std::size(data::kActions) && data::kActions[next].tick <= tick; next++)
    {
        const data::Action& action = data::kActions[next];
        const auto value = [&action](int i)
        {
            return action.values[i];
        };
        const auto u16 = [&value](int i)
        {
            return static_cast<uint16_t>(value(i));
        };
        switch (action.kind)
        {
        case 0:
            {
                const dse::StartParameters parameters = {.flags = static_cast<uint8_t>(value(2)),
                                                         .delay_ms = static_cast<int16_t>(value(3)),
                                                         .tempo = static_cast<int16_t>(value(4)),
                                                         .tempo_ms = u16(5),
                                                         .bend = static_cast<int16_t>(value(6)),
                                                         .bend_ms = u16(7),
                                                         .volume = static_cast<int16_t>(value(8)),
                                                         .volume_ms = u16(9),
                                                         .pan = u16(10),
                                                         .pan_ms = u16(11)};
                if (!driver.PlayEffect(u16(0), u16(1), parameters, u16(12)))
                {
                    refused.emplace_back(tick, value(1));
                }
                break;
            }
        case 1:
            driver.StopSong(static_cast<uint32_t>(value(0)));
            break;
        case 2:
            driver.StopEffect(u16(0), u16(1), u16(2), static_cast<uint32_t>(value(3)));
            break;
        case 3:
            driver.StopHandle(u16(0), static_cast<uint32_t>(value(1)));
            break;
        default:
            driver.StopEffects(static_cast<uint32_t>(value(0)));
            break;
        }
    }
}

// The song with the sound effects that start and stop at the ticks of dse_driver_test_effects.h: steals of the pool's
// sequences, the limits of an effect's instances and of a group's, the priorities, the handles, every fade of a start,
// a start at a tempo of 0 and each kind of stop. Effect 13 stops all three instances of effect 12. Effect 14 then
// takes the sequence of effect 2, whose second track doesn't play again. Each block's hash of the model's commands
// matches the game's. The effects that the model refuses are those of slot 0, of slot 16 past the table, the second
// instance of effect 4, effect 6 while effect 5 plays, effect 8 while no sequence has its priority or more, effect 9
// with its five tracks, and effect 4 while effect 4 plays with the same handle.
//
// With `copy_tick`, the driver goes on from that tick as a copy of a copy of itself, and its first state is gone by
// then. The copy then plays as the driver does.
void TestEffects(std::optional<int> copy_tick = std::nullopt)
{
    namespace data = dse_driver_test_effects;
    const dse::Song song = dse::Song::Parse(SongFile());
    const dse::WaveBank bank = dse::WaveBank::Parse(BankFile());
    const dse::WaveBank main_bank = dse::WaveBank::Parse(MainBankFile());
    dse::Driver driver;
    driver.AddBank(bank, 0);
    XSFLIB_CHECK(driver.AddEffects(dse::SoundEffects::Parse(EffectsFile())) == kEffectsId);
    XSFLIB_CHECK(!driver.AddEffects(dse::SoundEffects::Parse(EffectsFile())));
    driver.PlaceWaves(kBankId, main_bank, kSamples);
    driver.PlaySong(song);

    std::size_t next = 0;
    std::vector<std::pair<int, int>> refused;
    CheckBlocks(driver, data::kBlockHashes, data::kStatus, data::kBlockTicks,
                [&](int tick)
                {
                    if (tick == copy_tick)
                    {
                        std::vector<dse::VoiceView> voices;
                        std::vector<dse::ChannelView> channels;
                        for (int i = 0; i < dse::Driver::kVoices; i++)
                        {
                            voices.push_back(driver.GetVoice(i));
                        }
                        for (int i = 0; i < driver.ChannelCount(); i++)
                        {
                            channels.push_back(driver.GetChannel(i));
                        }
                        const dse::Driver copy(driver);
                        driver = dse::Driver();
                        driver = copy;
                        for (int i = 0; i < dse::Driver::kVoices; i++)
                        {
                            XSFLIB_CHECK(driver.GetVoice(i) == voices[static_cast<std::size_t>(i)]);
                        }
                        for (int i = 0; i < driver.ChannelCount(); i++)
                        {
                            XSFLIB_CHECK(driver.GetChannel(i) == channels[static_cast<std::size_t>(i)]);
                        }
                    }
                    RunActions(driver, tick, next, refused);
                });
    const std::vector<std::pair<int, int>> expected = {{82, 4},  {84, 0},  {85, 16}, {114, 6},
                                                       {134, 8}, {150, 9}, {262, 4}};
    XSFLIB_CHECK(refused == expected);
}

// A game that holds voices, as Ni no Kuni's stream player holds 10 to 15 (dse::HeldVoicesOf). With voices 8 to 13
// held, the voices of key group 2, and their channels playing, no note takes a held voice: key group 2's notes find no
// voice, and the others play on the other voices. The driver sends the held channels nothing. Without the hold, the
// driver stops the idle ones among them within its first ticks. Key group 1, of two voices, ends at voice 15, which
// the test doesn't hold: a key group at its limit can free the voice at the top of its range, and the model doesn't
// follow that for a held voice (Driver::HoldVoices).
void TestHeldVoices()
{
    const dse::Song song = dse::Song::Parse(SongFile());
    const dse::WaveBank bank = dse::WaveBank::Parse(BankFile());
    const dse::WaveBank main_bank = dse::WaveBank::Parse(MainBankFile());
    constexpr uint16_t kHeld = 0x3F00;
    const auto play = [&](uint16_t held, int ticks)
    {
        dse::Driver driver;
        driver.HoldVoices(held);
        driver.AddBank(bank, 0);
        driver.PlaceWaves(kBankId, main_bank, kSamples);
        driver.PlaySong(song);
        std::vector<ntdlib::ntr::snd::CommandList> lists;
        for (int i = 0; i < ticks; i++)
        {
            lists.push_back(driver.Tick(kHeld));
            for (int v = 0; v < dse::Driver::kVoices; v++)
            {
                XSFLIB_CHECK(!(held >> v & 1) || !driver.GetVoice(v).allocated);
            }
        }
        return lists;
    };

    int set_ups = 0;
    bool held_untouched = true;
    for (const ntdlib::ntr::snd::CommandList& list : play(kHeld, 2000))
    {
        for (const ntdlib::ntr::snd::Command& command : list)
        {
            using ntdlib::ntr::snd::CommandId;
            if (command.id == CommandId::kSetUpPcmChannel || command.id == CommandId::kSetUpPsgChannel ||
                command.id == CommandId::kSetUpNoiseChannel)
            {
                set_ups++;
                held_untouched = held_untouched && !(kHeld >> ntdlib::ntr::snd::SetUpChannel(command) & 1);
            }
            else
            {
                held_untouched = held_untouched && (command.args[0] & kHeld) == 0;
            }
        }
    }
    XSFLIB_CHECK(set_ups > 0 && held_untouched);

    bool stopped = false;
    for (const ntdlib::ntr::snd::CommandList& list : play(0, 3))
    {
        stopped =
            stopped ||
            std::ranges::any_of(
                list, [](const ntdlib::ntr::snd::Command& command)
                { return command.id == ntdlib::ntr::snd::CommandId::kStopTimer && (command.args[0] & kHeld) != 0; });
    }
    XSFLIB_CHECK(stopped);
}

// The damper holds a note past its end, then goes off. The driver's code then breaks its lists of notes, and the game's
// code soon loops for ever. The model stops with an error.
void TestDamperOverEndedNote()
{
    const dse::Song song = dse::Song::Parse(SongFile({Join({{0, 0, 0, 0},
                                                            {0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xBF, 0x7F},
                                                            Note(0x60, 0, 0, 0x0C, 1),
                                                            {0x92, 0x30, 0xBF, 0x00, 0x92, 0x30, 0x98}})}));
    const dse::WaveBank bank = dse::WaveBank::Parse(BankFile());
    const dse::WaveBank main_bank = dse::WaveBank::Parse(MainBankFile());
    dse::Driver driver;
    driver.AddBank(bank, 0);
    driver.PlaceWaves(kBankId, main_bank, kSamples);
    driver.PlaySong(song);
    const std::string error = ErrorOf<std::runtime_error>(
        [&]
        {
            for (int i = 0; i < 500; i++)
            {
                driver.Tick(0);
            }
        });
    XSFLIB_CHECK(error.find("damper") != std::string::npos);
}

// Code 0xCB sets one of a channel's three send levels in the revolution build (0x8014DDA0 in Line Attack Heroes' main
// program): send 1 to 0x50, then send 2 to 0x7F. A send of 3 changes nothing. The later build skips the two bytes.
// Both builds read the volume event after them.
void TestSendLevels()
{
    const Bytes conductor = {0, 0, 0, 0, 0xA4, 0x78, 0x92, 0x30, 0x98};
    const Bytes sends = {1,    1,    0,    0,    0xCB, 0x01, 0x50, 0xCB, 0x02,
                         0x7F, 0xCB, 0x03, 0x40, 0xE0, 0x30, 0x92, 0x30, 0x98};
    const dse::Song song = dse::Song::Parse(SongFile({conductor, sends}));
    dse::Driver revolution(dse::Build::kRevolution, dse::Driver::kRevolutionTickMicroseconds);
    dse::Driver later;

    for (dse::Driver* driver : {&revolution, &later})
    {
        driver->PlaySong(song);
        driver->Follow(dse::Driver::kSong);
        for (int tick = 0; tick < 4; tick++)
        {
            driver->Tick(0);
        }
    }

    XSFLIB_CHECK(revolution.GetChannel(1).sends == (std::array<uint8_t, 3>{0, 0x50, 0x7F}));
    XSFLIB_CHECK(revolution.GetChannel(1).volume == 0x30);
    XSFLIB_CHECK(later.GetChannel(1).sends == (std::array<uint8_t, 3>{}));
    XSFLIB_CHECK(later.GetChannel(1).volume == 0x30);
}

// Code 0xCB marks each voice of the channel with 0x80 in the revolution build, for the voice's next update (0x8014DDA0
// in Line Attack Heroes' main program). A note starts a voice on channel 1, and 0xCB runs a quarter note later. Before
// the next event of the track, the voice has the mark. The later build skips the two bytes and marks nothing.
void TestSendMarks()
{
    const Bytes conductor = {0, 0, 0, 0, 0xA4, 0x78, 0x92, 0x60, 0x98};
    const Bytes track = Join({{1, 1, 0, 0, 0xA9, 0x7F, 0xAA, 0x00, 0xAC, 0x00, 0xE0, 0x7F},
                              Note(0x60, 0, 0, 0x60, 1),
                              {0x92, 0x30, 0xCB, 0x01, 0x50, 0xE0, 0x30, 0x92, 0x30, 0x98}});
    const dse::Song song = dse::Song::Parse(SongFile({conductor, track}));
    const dse::WaveBank bank = dse::WaveBank::Parse(BankFile());
    const dse::WaveBank main_bank = dse::WaveBank::Parse(MainBankFile());
    const auto marks_after = [&](dse::Driver& driver)
    {
        std::vector<uint16_t> marks;
        bool sent = false;
        dse::SequenceHooks hooks;
        hooks.on_event = [&](const dse::EventStart& event)
        {
            if (event.track == 1 && event.code == 0xCB)
            {
                sent = true;
            }
            else if (sent && event.track == 1 && event.code == 0xE0)
            {
                for (int v = 0; v < dse::Driver::kVoices; v++)
                {
                    const dse::VoiceView voice = driver.GetVoice(v);
                    if (voice.allocated && voice.channel == 1)
                    {
                        marks.push_back(voice.marks);
                    }
                }
            }
        };
        driver.AddBank(bank, 0);
        driver.PlaceWaves(kBankId, main_bank, kSamples);
        driver.SetHooks(std::move(hooks));
        driver.PlaySong(song);
        driver.Follow(dse::Driver::kSong);
        for (int tick = 0; tick < 300; tick++)
        {
            driver.Tick(0xFFFF);
        }
        driver.SetHooks({});

        return marks;
    };
    dse::Driver revolution(dse::Build::kRevolution, dse::Driver::kRevolutionTickMicroseconds);
    dse::Driver later;

    const std::vector<uint16_t> revolution_marks = marks_after(revolution);
    const std::vector<uint16_t> later_marks = marks_after(later);

    XSFLIB_CHECK(revolution_marks.size() == 1 && (revolution_marks.at(0) & 0x80) != 0);
    XSFLIB_CHECK(later_marks.size() == 1 && (later_marks.at(0) & 0x80) == 0);
}

// SSD's reset of a channel clears its send levels (0x801500CC in Line Attack Heroes' main program). A sound effect sets
// send 0 of its channel 0 and ends. When it plays again, it takes the same sequence of the pool, and the reset of its
// channels clears the send level before its first tick.
void TestSendLevelsReset()
{
    const Effect sending{.tracks = {{0, 0, 0, 0, 0xCB, 0x00, 0x50, 0x98}}};
    dse::Driver driver(dse::Build::kRevolution, dse::Driver::kRevolutionTickMicroseconds);
    const std::optional<uint16_t> id =
        driver.AddEffects(dse::SoundEffects::Parse(dse_song_files::EffectsFile({sending}, kEffectsId)));
    XSFLIB_CHECK(id && driver.PlayEffect(*id, 0));
    driver.Follow(0);
    for (int tick = 0; tick < 4; tick++)
    {
        driver.Tick(0);
    }
    const std::array<uint8_t, 3> played = driver.GetChannel(0).sends;
    const int playing = driver.EffectsPlaying();

    const bool again = driver.PlayEffect(*id, 0);

    XSFLIB_CHECK(played == (std::array<uint8_t, 3>{0x50, 0, 0}) && playing == 0);
    XSFLIB_CHECK(again && driver.GetChannel(0).sends == (std::array<uint8_t, 3>{}));
}

// What TestVoiceCount's notes leave: the driver's voices, the voices taken, and the refusals of the notes' splits.
struct Played
{
    friend bool operator==(const Played&, const Played&) = default;

    int voices = 0;
    int taken = 0;
    int refused_in_group = 0;
    int refused_by_all = 0;
};

// SSD takes voices only below the count that a title's settings give it (Driver::SetVoiceCount). Notes start at once on
// one track. Program 0's key group takes any voice: with SSD's default of 64 voices three notes take three voices, and
// with a count of 2 the third finds every voice taken (NoteEvent::refused_by_all). Program 2's key group takes voices
// 8 to 13: the seventh of seven notes finds every voice of the range taken (NoteEvent::refused_in_group). A game may
// give the later build fewer than its 16 voices, as Nine Hours, Nine Persons, Nine Doors gives it 14
// (dse::VoiceCountOf): with a count of 2 the third note finds every voice taken, and voices 2 to 15 stay free. Program
// 2's range then ends at voice 9 with a count of 10: two of seven notes find a voice.
void TestVoiceCount()
{
    const dse::WaveBank bank = dse::WaveBank::Parse(BankFile());
    const dse::WaveBank main_bank = dse::WaveBank::Parse(MainBankFile());
    const auto play =
        [&](uint8_t program, int notes, std::optional<int> count, dse::Build build = dse::Build::kRevolution)
    {
        const Bytes conductor = {0, 0, 0, 0, 0xA4, 0x78, 0x92, 0x60, 0x98};
        Bytes track = {1, 1, 0, 0, 0xA9, 0x7F, 0xAA, 0x00, 0xAC, program, 0xE0, 0x7F};
        for (int n = 0; n < notes; n++)
        {
            track = Join({track, Note(0x60, n % 12, n / 12, 0x60, 1)});
        }
        track = Join({track, {0x92, 0x30, 0x98}});
        const dse::Song song = dse::Song::Parse(SongFile({conductor, track}));
        dse::Driver driver(build, build == dse::Build::kRevolution ? dse::Driver::kRevolutionTickMicroseconds
                                                                   : dse::Driver::kTickMicroseconds);
        if (count)
        {
            driver.SetVoiceCount(*count);
        }
        driver.AddBank(bank, 0);
        driver.PlaceWaves(kBankId, main_bank, kSamples);
        Played played;
        dse::SequenceHooks hooks;
        hooks.on_note = [&played](const dse::NoteEvent& note)
        {
            played.refused_in_group += note.refused_in_group;
            played.refused_by_all += note.refused_by_all;
        };
        driver.SetHooks(std::move(hooks));
        driver.PlaySong(song);
        driver.Follow(dse::Driver::kSong);
        for (int tick = 0; tick < 4; tick++)
        {
            driver.Tick(0);
        }
        played.voices = driver.VoiceCount();
        const int records = build == dse::Build::kRevolution ? driver.VoiceCount() : dse::Driver::kVoices;
        for (int v = 0; v < records; v++)
        {
            played.taken += driver.GetVoice(v).allocated ? 1 : 0;
        }

        return played;
    };

    const Played all = play(0, 3, std::nullopt);
    const Played two = play(0, 3, 2);
    const Played group = play(2, 7, std::nullopt);

    XSFLIB_CHECK(all == (Played{.voices = dse::Driver::kRevolutionVoices, .taken = 3}));
    XSFLIB_CHECK(two == (Played{.voices = 2, .taken = 2, .refused_by_all = 1}));
    XSFLIB_CHECK(group == (Played{.voices = dse::Driver::kRevolutionVoices, .taken = 6, .refused_in_group = 1}));
    const Played later_all = play(0, 3, std::nullopt, dse::Build::kLater);
    const Played later_two = play(0, 3, 2, dse::Build::kLater);
    const Played later_group = play(2, 7, 10, dse::Build::kLater);
    XSFLIB_CHECK(later_all == (Played{.voices = dse::Driver::kVoices, .taken = 3}));
    XSFLIB_CHECK(later_two == (Played{.voices = 2, .taken = 2, .refused_by_all = 1}));
    XSFLIB_CHECK(later_group == (Played{.voices = 10, .taken = 2, .refused_in_group = 5}));
    dse::Driver revolution(dse::Build::kRevolution, dse::Driver::kRevolutionTickMicroseconds);
    dse::Driver later;
    XSFLIB_CHECK(xsflib::testing::Throws<std::invalid_argument>([&] { revolution.SetVoiceCount(0); }));
    XSFLIB_CHECK(xsflib::testing::Throws<std::invalid_argument>([&] { revolution.SetVoiceCount(65); }));
    XSFLIB_CHECK(xsflib::testing::Throws<std::invalid_argument>([&] { later.SetVoiceCount(0); }));
    XSFLIB_CHECK(xsflib::testing::Throws<std::invalid_argument>([&] { later.SetVoiceCount(17); }));
}

// A key group at its limit whose voices all started in the same tick (dse::kKeyGroupOverflow), as in Pokémon Mystery
// Dungeon: Explorers of Sky's song 156, on the files of dse_song_files::KeyGroupOverflowSong. Key group 2 takes the
// driver's last voice. The game's code frees the last voice for track 2's second split: track 1's note goes. The fix
// plays the second split on voice 1, and track 1's note plays on. KnownBugs decides: the console's mode and kPlay play
// the bug, and the enhanced mode and kFix play the fix, in each build of the DS. With 16 voices the last voice is 15.
// Nine Hours, Nine Persons, Nine Doors gives the later build 14 voices (dse::VoiceCountOf). Key group 1's range then
// ends at voice 13, and the game's code frees voice 13. The game's song M12_BGM_D_05 reaches this case.
void TestKeyGroupOverflow()
{
    const dse::WaveBank main_bank = dse::WaveBank::Parse(MainBankFile());
    const auto tracks_of_voices = [&](dse::Build build, xsflib::KnownBugs bugs, int voices)
    {
        const auto last = static_cast<uint8_t>(voices - 1);
        const dse_song_files::KeyGroupOverflowFiles files = dse_song_files::KeyGroupOverflowSong(last);
        const dse::Song song = dse::Song::Parse(files.song);
        const dse::WaveBank bank = dse::WaveBank::Parse(files.bank);
        dse::Driver driver(build, dse::Driver::kTickMicroseconds, bugs);
        driver.SetVoiceCount(voices);
        driver.AddBank(bank, 0);
        driver.PlaceWaves(kBankId, main_bank, kSamples);
        driver.PlaySong(song);
        driver.Tick(0);
        driver.Tick(0);
        std::array<int, 3> tracks = {};
        for (std::size_t i = 0; const int v : {0, 1, int{last}})
        {
            const dse::VoiceView voice = driver.GetVoice(v);
            tracks[i++] = voice.allocated ? voice.track : -1;
        }

        return tracks;
    };

    constexpr std::array<int, 3> kPlayed = {2, -1, 2};
    constexpr std::array<int, 3> kFixed = {2, 2, 1};
    constexpr int kNineHoursVoices = 14;
    using xsflib::KnownBugSetting;
    for (const auto& [build, voices] : std::initializer_list<std::pair<dse::Build, int>>{
             {dse::Build::kLater, dse::Driver::kVoices},
             {dse::Build::kEarlier, dse::Driver::kVoices},
             {dse::Build::kMiddle, dse::Driver::kVoices},
             {dse::Build::kLateMiddle, dse::Driver::kVoices},
             {dse::Build::kOldest, dse::Driver::kVoices},
             {dse::Build::kLater, kNineHoursVoices},
         })
    {
        XSFLIB_CHECK(tracks_of_voices(build, {}, voices) == kPlayed);
        XSFLIB_CHECK(tracks_of_voices(build, xsflib::KnownBugs(KnownBugSetting::kFollowMode, false), voices) ==
                     kPlayed);
        XSFLIB_CHECK(tracks_of_voices(build, xsflib::KnownBugs(KnownBugSetting::kPlay, true), voices) == kPlayed);
        XSFLIB_CHECK(tracks_of_voices(build, xsflib::KnownBugs(KnownBugSetting::kFollowMode, true), voices) == kFixed);
        XSFLIB_CHECK(tracks_of_voices(build, xsflib::KnownBugs(KnownBugSetting::kFix, false), voices) == kFixed);
    }
}

// The change of code that plays the fix of dse::kKeyGroupOverflow applies to the code of Explorers of Sky and of Time
// (and Darkness, whose routine is Time's), and of Nine Hours, Nine Persons, Nine Doors, by their original words, and to
// no other code. The fixed words differ from the original words at the same addresses. Nine Hours takes Sky's words
// 0x2844 bytes higher, and Time's words at Nine Hours' addresses take no fix.
void TestKeyGroupOverflowCode()
{
    const auto code_with = [](uint32_t first, uint32_t last, const std::vector<std::pair<uint32_t, uint32_t>>& words)
    {
        ntdlib::ntr::LoadedCode code{.address = first, .bytes = std::vector<uint8_t>(last - first, 0)};
        for (const auto& [address, value] : words)
        {
            xsflib::StoreLe32(&code.bytes[address - first], value);
        }

        return code;
    };
    const ntdlib::ntr::LoadedCode sky = code_with(0x02074000, 0x02075000,
                                                  {{0x02074688, 0xE1A0E004},
                                                   {0x020746F0, 0xE59F1080},
                                                   {0x020746F4, 0xE3A00F57},
                                                   {0x020746F8, 0xE026109E},
                                                   {0x020746FC, 0xE1A00006}});
    const ntdlib::ntr::LoadedCode time = code_with(0x02065000, 0x02066000,
                                                   {{0x020651BC, 0xE1A0E004},
                                                    {0x02065224, 0xE59F107C},
                                                    {0x02065228, 0xE3A00F57},
                                                    {0x0206522C, 0xE025109E},
                                                    {0x02065230, 0xE1A00005}});
    const ntdlib::ntr::LoadedCode nine_hours = code_with(0x02076000, 0x02077000,
                                                         {{0x02076ECC, 0xE1A0E004},
                                                          {0x02076F34, 0xE59F1080},
                                                          {0x02076F38, 0xE3A00F57},
                                                          {0x02076F3C, 0xE026109E},
                                                          {0x02076F40, 0xE1A00006}});
    const ntdlib::ntr::LoadedCode other = code_with(0x02065000, 0x02066000, {{0x020651BC, 0xE1A0E004}});
    const ntdlib::ntr::LoadedCode time_at_nine_hours = code_with(0x02076000, 0x02077000,
                                                                 {{0x02076ECC, 0xE1A0E004},
                                                                  {0x02076F34, 0xE59F107C},
                                                                  {0x02076F38, 0xE3A00F57},
                                                                  {0x02076F3C, 0xE025109E},
                                                                  {0x02076F40, 0xE1A00005}});

    const std::vector<dse::CodeFix> sky_fixes = dse::CodeFixesOf(sky);
    const std::vector<dse::CodeFix> time_fixes = dse::CodeFixesOf(time);
    const std::vector<dse::CodeFix> nine_hours_fixes = dse::CodeFixesOf(nine_hours);

    XSFLIB_CHECK(dse::CodeFixesOf(other).empty());
    XSFLIB_CHECK(dse::CodeFixesOf(time_at_nine_hours).empty());
    XSFLIB_CHECK(sky_fixes.size() == 1 && time_fixes.size() == 1 && nine_hours_fixes.size() == 1);
    for (const dse::CodeFix& fix : {sky_fixes.at(0), time_fixes.at(0), nine_hours_fixes.at(0)})
    {
        XSFLIB_CHECK(fix.bug == &dse::kKeyGroupOverflow && fix.original.size() == 5 && fix.fixed.size() == 5);
        for (std::size_t i = 0; i < fix.original.size() && i < fix.fixed.size(); i++)
        {
            XSFLIB_CHECK(fix.original[i].address == fix.fixed[i].address &&
                         fix.original[i].value != fix.fixed[i].value);
        }
    }
    XSFLIB_CHECK(sky_fixes.at(0).fixed[0].value == 0xE284E001 && time_fixes.at(0).fixed[4].value == 0xEA000015);
    for (std::size_t i = 0; i < 5; i++)
    {
        XSFLIB_CHECK(nine_hours_fixes.at(0).fixed[i].address == sky_fixes.at(0).fixed[i].address + 0x2844 &&
                     nine_hours_fixes.at(0).fixed[i].value == sky_fixes.at(0).fixed[i].value);
    }
}

} // namespace

// Track 1's loop holds its end and nothing else. The loop point takes one command, and each pass of the loop one more.
// The tick that starts the track stops at kCommandBudget commands, with the end as the next command. The file ends with
// the track's 6 bytes, 2 bytes of padding and the 16 bytes of the last chunk.
void TestHang()
{
    const Bytes file = SongFile({{0, 0, 0, 0, 0xA4, 0x78, 0x92, 0x30, 0x98}, {1, 1, 0, 0, 0x99, 0x98}});
    const dse::Song song = dse::Song::Parse(file);
    const dse::WaveBank bank = dse::WaveBank::Parse(BankFile());
    const dse::WaveBank main_bank = dse::WaveBank::Parse(MainBankFile());
    dse::Driver driver;
    driver.AddBank(bank, 0);
    driver.PlaceWaves(kBankId, main_bank, kSamples);
    driver.PlaySong(song);
    std::optional<dse::Hang> hang;
    try
    {
        for (int tick = 0; tick < 100; tick++)
        {
            driver.Tick(0);
        }
    }
    catch (const dse::Hang& e)
    {
        hang = e;
    }
    XSFLIB_CHECK(hang && hang->TrackIndex() == 1 && hang->Offset() == file.size() - 16 - 8 + 5);
    XSFLIB_CHECK(hang &&
                 std::string(hang->what()) == "track 1 runs 100000 commands in a tick without waiting, up to offset " +
                                                  xsflib::Hex(static_cast<uint32_t>(file.size() - 19), 0, true) +
                                                  ": the sequence hangs");
}

int main(int argc, char** argv)
{
    if (const auto folder = xsflib::testing::WriteFolder(argc, argv))
    {
        return xsflib::testing::WriteFiles("dse_driver_test", *folder,
                                           {{"song.smd", SongFile()},
                                            {"bank.swd", BankFile()},
                                            {"main.swd", MainBankFile()},
                                            {"effects.sed", EffectsFile()},
                                            {"song_earlier.smd", SongFile(EarlierTracks())}});
    }

    TestFilesRead();
    TestPlaceWaves();
    TestViewsWithoutSong();
    TestSong();
    TestEarlierSong();
    TestReleaseTicks();
    TestEffects();
    TestEffects(200);
    TestHeldVoices();
    TestDamperOverEndedNote();
    TestSendLevels();
    TestSendMarks();
    TestSendLevelsReset();
    TestVoiceCount();
    TestKeyGroupOverflow();
    TestKeyGroupOverflowCode();
    TestHang();
    return xsflib::testing::Summary("dse_driver_test");
}
