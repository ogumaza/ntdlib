// SPDX-License-Identifier: MIT

#include "ntdlib/cafe/snd/game_effects.h"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <string_view>
#include <vector>

#include "ntdlib/cafe/snd/known_archives.h"

namespace ntdlib::cafe::snd
{

namespace
{

// A parameter's float, as its bits.
constexpr uint32_t F(float value)
{
    return std::bit_cast<uint32_t>(value);
}

// Nintendo Land's flag of the threaded path, the first byte of its word.
constexpr uint32_t kThreaded = 0x01000000;

const std::vector<GameEffects>& KnownGameEffects()
{
    static const std::vector<GameEffects> kGames = {
        // Animal Crossing: amiibo Festival. bbq::settingAudio (0x02345D84) puts an FxDelay on the TV's aux A at boot: a
        // delay of 300 ms, a feedback of 0.4, an output gain of 1, a longest delay of 500 ms and the low-pass filter
        // open. The game's scenes set no other effect. AXInitWithParams starts the 32 kHz renderer (0x020EEF7C).
        {.game = "Animal Crossing: amiibo Festival",
         .archive_sha1s = {kAmiiboFestivalSha1, kAmiiboFestivalArc1Sha1, kAmiiboFestivalDoubutsugoSha1},
         .renderer_rate = 32000,
         .setups = {{kEffectDeviceTv, 0, EffectType::kDelay, {F(300.0f), F(0.4f), F(1.0f), F(500.0f), F(1.0f)}, {}}}},
        // Mario Party 10. At boot, mp::audio::setting (0x02E1F280) sets up the preset EFFECT_A_COMMON.
        // NdSysAudio::appendFxReverbStd (0x020EF394) then puts an FxReverbStd on the TV's aux A: a pre-delay of 10 ms,
        // a fused time of 2.2 s, a coloration of 0.6, a damping of 0.3, an output gain of 1, early mode 4, a longest
        // pre-delay of 50 ms, fused mode 4, an early gain of 0.3 and a fused gain of 0.55. The GamePad gets the same
        // reverb. No later scene changes aux A. The modules of the boards and the minigames import only
        // NdSysAudio::settingScene (0x020E4A9C) from the effect calls. settingScene clears bus B on both devices
        // (resetScene, 0x020E48B8) and sets the scene's preset on bus B (0x020FE168). The other calls of setFxPreset in
        // the executable are in that function. AXInitWithParams starts the 32 kHz renderer (0x020E2A44).
        {.game = "Mario Party 10",
         .archive_sha1s = {kMarioParty10Sha1, kMarioParty10Arc1Sha1, kMarioParty10LocSha1},
         .renderer_rate = 32000,
         .setups = {{kEffectDeviceTv,
                     0,
                     EffectType::kReverbStd,
                     {F(0.01f), F(2.2f), F(0.6f), F(0.3f), F(1.0f), 4, F(0.05f), 4, F(0.3f), F(0.55f)},
                     {}}}},
        // Wii Party U (Rev 1). At boot, np::snd::setting (0x031BDF34) loads sound/common/NEXPY_PRESETS.bin and sets up
        // its preset SND_EFFECT_AUXA_00 for the TV. NdSysAudio::setFxPreset (0x0229463C) then puts the preset's one
        // effect on the TV's aux A through appendFxReverbHi (0x0229430C): an FxReverbHi with a pre-delay of 10 ms, a
        // fused time of 2 s, a coloration of 0.6, a damping of 0.4, a crosstalk of 0.1, an output gain of 1, early mode
        // 4, a longest pre-delay of 50 ms, fused mode 4, an early gain of 0.35 and a fused gain of 0.45. The GamePad
        // gets the same reverb from SND_EFFECT_AUXA_00_DRC. Nothing changes aux A later. The scenes' settings
        // (0x022960A8) and the minigames' modules set bus B only, and the vocal archives (0x022978D4) set bus C. The
        // game's nw::snd calls snd_user.rpl. The game starts AX with snd_core's AXInit: the 32 kHz renderer.
        {.game = "Wii Party U",
         .archive_sha1s = {kWiiPartyUSha1},
         .library = EffectLibrary::kSndUser,
         .renderer_rate = 32000,
         .setups = {{kEffectDeviceTv,
                     0,
                     EffectType::kReverbHi,
                     {F(0.01f), F(2.0f), F(0.6f), F(0.4f), F(0.1f), F(1.0f), 4, F(0.05f), 4, F(0.35f), F(0.45f)},
                     {}}}},
        // Nintendo Land. The game's code defines two effect classes, a reverb (constructor 0x02018784) and a delay
        // (0x020179C8). As each attraction's scene starts, its sound manager's set-up (slot +0x54 of its vtable) calls
        // 0x0201F918 twice. Each call makes a reverb and gives it the scene's parameters. The set-up appends one reverb
        // to the TV's aux A and the other to the GamePad's (0x0201FB30). Every scene gives an all-pass coefficient of
        // 0.6, a damping of 0.4 and a gain of 1, the 32 kHz tables, and the threaded path with a ring of 8 frames and a
        // start of 4. The plaza's set-up (0x028D4D2C) appends the delay and then a reverb to the TV's aux A, at the
        // 48 kHz rate. The plaza's set-up also puts level meters on both devices' aux A. The meters leave the sound as
        // it is. Each effect here lists the attraction's sequences that send to aux A, by their indices in lunch.bfsar.
        // Their labels start with the attraction's prefix. The addresses below are the set-up's first call. Animal
        // Crossing: Sweet Day (DBT, 0x028B8468), Captain Falcon's Twister Race (FZR, 0x028BC1CC) and Yoshi's Fruit
        // Cart (YSI, 0x028DBB5C) set reverbs too. None of their sequences sends to aux A. The game starts AX with
        // snd_core's AXInit: the 32 kHz renderer.
        {.game = "Nintendo Land",
         .archive_sha1s = {kNintendoLandSha1},
         .library = EffectLibrary::kNone,
         .renderer_rate = 32000,
         .setups =
             {
                 // The plaza (TTL): SE_TTL_STATUE_Gwr_Seaweed. A delay of 0.04 ms at 48 kHz, one sample, without
                 // feedback, at a level of 0.5 and a damping of 0.3. Then a reverb without the pre-delay and the early
                 // reflection (set 0, a level of 0), a decay of 3 s and a level of 1.
                 {kEffectDeviceTv,
                  0,
                  EffectType::kNintendoLandDelay,
                  {F(0.04f), F(0.0f), F(0.5f), F(0.3f), 1, kThreaded, 8, 4},
                  {816}},
                 {kEffectDeviceTv,
                  0,
                  EffectType::kNintendoLandReverb,
                  {F(0.0f), F(3.0f), F(0.6f), F(0.4f), F(1.0f), 0, 0, F(0.0f), F(1.0f), 1, kThreaded, 8, 4},
                  {816}},
                 // Octopus Dance (GWR, 0x028BD6D8): a pre-delay of 20 ms, a decay of 1 s, early reflection 1, set 3, an
                 // early level of 0.1 and a level of 0.9. SE_GWR_CORECT_L, SE_GWR_CORECT, SE_GWR_OCT_L_HIT, and the
                 // TV's and GamePad's SUBMARINE_HIT, BOAT_HIT, SEAWEED_HIT and HEART_HIT.
                 {kEffectDeviceTv,
                  0,
                  EffectType::kNintendoLandReverb,
                  {F(0.02f), F(1.0f), F(0.6f), F(0.4f), F(1.0f), 1, 3, F(0.1f), F(0.9f), 0, kThreaded, 8, 4},
                  {1159, 1160, 1200, 1201, 1202, 1203, 1204, 1205, 1206, 1207, 1208}},
                 // Luigi's Ghost Mansion (LIG, 0x028C0E50): as Octopus Dance, with early reflection 3.
                 // SE_LIG_S_TUTORIAL_START, SE_LIG_S_COUNT_DOWN and SE_LIG_S_TIMEUP.
                 {kEffectDeviceTv,
                  0,
                  EffectType::kNintendoLandReverb,
                  {F(0.02f), F(1.0f), F(0.6f), F(0.4f), F(1.0f), 3, 3, F(0.1f), F(0.9f), 0, kThreaded, 8, 4},
                  {1216, 1217, 1218}},
                 // Metroid Blast (MTR, 0x028C496C): as Octopus Dance, with early reflection 5 and set 4. The five
                 // SE_MTR_COUNTDOWN sounds, SE_MTR_S_REMAIN_30, SE_MTR_PLAYER_SNIPE_ALERT and SE_MTR_SAMS_SEARCH.
                 {kEffectDeviceTv,
                  0,
                  EffectType::kNintendoLandReverb,
                  {F(0.02f), F(1.0f), F(0.6f), F(0.4f), F(1.0f), 5, 4, F(0.1f), F(0.9f), 0, kThreaded, 8, 4},
                  {1311, 1312, 1313, 1314, 1315, 1320, 1348, 1378}},
                 // Takamaru's Ninja Castle (NZM, 0x028CA158): as Luigi's Ghost Mansion. SE_NZM_S_GAME_START,
                 // SE_NZM_NEBUTA_MOUTH_DAMAGE and SE_NZM_NEBUTA_DAMAGE_LAST.
                 {kEffectDeviceTv,
                  0,
                  EffectType::kNintendoLandReverb,
                  {F(0.02f), F(1.0f), F(0.6f), F(0.4f), F(1.0f), 3, 3, F(0.1f), F(0.9f), 0, kThreaded, 8, 4},
                  {1594, 1648, 1650}},
                 // Pikmin Adventure (PKM, 0x028CDAF8): as Octopus Dance, with early reflection 3 and set 5. Twelve
                 // sounds, from SE_PKM_PLAYER_FALL_GATE to SE_PKM_TONOSAMA_BREAK_EYE.
                 {kEffectDeviceTv,
                  0,
                  EffectType::kNintendoLandReverb,
                  {F(0.02f), F(1.0f), F(0.6f), F(0.4f), F(1.0f), 3, 5, F(0.1f), F(0.9f), 0, kThreaded, 8, 4},
                  {1767, 1802, 1828, 1864, 1885, 1886, 1914, 1967, 1968, 1999, 2000, 2018}},
                 // Battle Quest (ZLD, 0x028DDD70): as Luigi's Ghost Mansion. SE_ZLD_MAIN_TITLE and SE_ZLD_GATE_OPEN.
                 {kEffectDeviceTv,
                  0,
                  EffectType::kNintendoLandReverb,
                  {F(0.02f), F(1.0f), F(0.6f), F(0.4f), F(1.0f), 3, 3, F(0.1f), F(0.9f), 0, kThreaded, 8, 4},
                  {2078, 2155}},
             }},
    };

    return kGames;
}

} // namespace

const GameEffects* FindGameEffects(std::string_view archive_sha1)
{
    for (const GameEffects& game : KnownGameEffects())
    {
        if (std::ranges::find(game.archive_sha1s, archive_sha1) != game.archive_sha1s.end())
        {
            return &game;
        }
    }

    return nullptr;
}

} // namespace ntdlib::cafe::snd
