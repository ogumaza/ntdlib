// SPDX-License-Identifier: MIT

// The values that Donkey Kong Jungle Beat's code writes to port 0xb of some effects. Their sequences add the value at
// the port to a key. Most effects start by name with a count (0x8022f968 in the GameCube release's main.dol, 0x80260f20
// in the Wii release's). The audio manager's start of a sound with a count (0x8023f98c, 0x802678b0 on the Wii) writes
// the count to port 0xb of some of them (0x802405ac, 0x802686b0). Some of the game's objects write a value there after
// they start an effect (0x8024658c, 0x8026e2b0). Each table gives the effects whose first value isn't 0, with that
// first value, in the order of the rippers' driver profiles. The conversions and the profiles read them.

#pragma once

#include <array>
#include <cstdint>

namespace ntdlib::jaudio
{

// The port whose value the effects add to a key.
inline constexpr uint8_t kJungleBeatEffectPort = 0xb;

// An effect, by its sound ID, and the first value that the game's code writes to its port 0xb.
struct JungleBeatPortValue
{
    uint32_t effect = 0;
    uint16_t value = 0;
};

// The GameCube release. The game starts the first two with a count. A game object writes the third's value after the
// start (0x8024658c, from 0x80244aec).
// - JA_SE_PAUSE_MENU_CLAP_PARAM: the pause menu's setting of the microphone + 1 (0x801c89e4), after each step of the
//   setting (0x801c8964). The setting starts from the microphone's threshold (0x801c87f4): 6 from a new save's 75
//   (0x8021ddf4). The menu checks a step down first (0x801c8de4), to 5.
// - JA_SE_BEAT_POINT_ADD: the points added so far + 60 (0x802400c8), while they stay below a limit (0x80240090). Both
//   start at 0 (0x80240064). No code sets the limit. The game therefore never reaches the start.
// - JA_SE_OBJ_SOUND_BLOCK_DISAPPEAR: the entry of the table at 0x803f09a0 (8, 4, 1, 0) for the block's step
//   (0x80244aec). The step starts at 0 (0x802438cc) and goes on by 1 after each block (0x80243998). It goes back to 0
//   after 90 frames without one (0x80243940).
inline constexpr std::array<JungleBeatPortValue, 3> kJungleBeatPortValues = {{
    {0x8e, 6},
    {0x37, 60},
    {0x4000f, 8},
}};

// The Wii release, New Play Control! Donkey Kong Jungle Beat. The game starts the first five with a count. A game
// object writes the sixth's value after the start (0x8026e2b0, from 0x8026aea0).
// - JA_SE_PAUSE_MENU_CLAP_PARAM: the opening ceremony's count of hits + 1 (0x801cf75c). The count starts at 0
//   (0x801ced3c). With 0 at the port, the effect plays no note.
// - JA_SE_STAGE_RESULT_DEC: always 7 (0x801d53c0).
// - JA_SE_BLACK_FAIRY_REFLECT: (the reflections + 1) * 2 (0x8013c4a0). They start at 0 (0x8013a5b8).
// - JA_SE_BEAT_POINT_ADD: the points added so far + 60 (0x80268124). They start at 0 (0x802680b4).
// - JA_SE_MOOSHIN_CONTINUOUS_JUMP_H: a count of jumps, from 8 (0x802123dc). The count starts at 0 (0x801e4db4) and
//   rises by 1 after each jump's effect (0x801e5370).
// - JA_SE_OBJ_SOUND_BLOCK_DISAPPEAR: the entry of the table at 0x80500780 (8, 4, 1, 0) for the block's step
//   (0x8026bf6c). The step starts at 0 (0x8026aa10) and goes on by 1 after each block (0x8026aae0). It goes back to 0
//   after 90 frames without one (0x8026aa80).
inline constexpr std::array<JungleBeatPortValue, 6> kJungleBeatWiiPortValues = {{
    {0x8e, 1},
    {0xcc, 7},
    {0x169, 2},
    {0x37, 60},
    {0x18a, 8},
    {0x4000f, 8},
}};

} // namespace ntdlib::jaudio
