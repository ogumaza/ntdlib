// SPDX-License-Identifier: MIT

#include "ntdlib/rvl/snd/game_effects.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "xsflib/ascii.h"

#include "ntdlib/rsar/music.h"
#include "ntdlib/rvl/snd/game_setups.h"

namespace ntdlib::rvl::snd
{

namespace
{
EffectSetup Fixed(int bus, EffectType type, const EffectParams& params)
{
    EffectSetup setup;
    setup.bus = bus;
    setup.type = type;
    setup.params = params;

    return setup;
}

// FxReverbHi's parameters: preDelayTime, fusedTime, coloration, damping, crossTalk and outGain.
EffectSetup ReverbHi(float pre_delay, float time, float coloration, float damping, float crosstalk, float out)
{
    return Fixed(0, EffectType::kReverbHi, FloatParams({pre_delay, time, coloration, damping, crosstalk, out}));
}

// FxChorus's default parameters (FxChorus::FxChorus, 0x80039d88): delayTime 10 ms, depth 0.5 and rate 1 Hz.
EffectSetup DefaultChorus(int bus)
{
    return Fixed(bus, EffectType::kChorus, FloatParams({10.0f, 0.5f, 1.0f}));
}

// The modes and gains of the reverbs of 2008: earlyMode, preDelayTimeMax, fusedMode, earlyGain and fusedGain.
struct Reverb2008
{
    uint32_t early_mode;
    float pre_delay_time_max;
    uint32_t fused_mode;
    float early_gain;
    float fused_gain;
};

// Puts a 2008 reverb's outGain, modes and gains into `params`, at the places that `words` gives.
void PutReverb2008(EffectParams& params, const Reverb2008Words& words, float out, const Reverb2008& more)
{
    const auto put = [&params](int word, uint32_t value)
    {
        params[static_cast<std::size_t>(word)] = value;
    };

    put(words.out_gain, std::bit_cast<uint32_t>(out));
    put(words.early_mode, more.early_mode);
    put(words.pre_delay_time_max, std::bit_cast<uint32_t>(more.pre_delay_time_max));
    put(words.fused_mode, more.fused_mode);
    put(words.early_gain, std::bit_cast<uint32_t>(more.early_gain));
    put(words.fused_gain, std::bit_cast<uint32_t>(more.fused_gain));
}

// FxReverbHi of 2008 on bus A: preDelayTime, fusedTime, coloration, damping, crossTalk, outGain, then the modes and
// gains.
EffectSetup ReverbHi2008(float pre_delay, float time, float coloration, float damping, float crosstalk, float out,
                         const Reverb2008& more)
{
    EffectParams params = FloatParams({pre_delay, time, coloration, damping, crosstalk});
    PutReverb2008(params, kReverbHi2008Words, out, more);

    return Fixed(0, EffectType::kReverbHi2008, params);
}

// FxReverbStd of 2008 on bus A: preDelayTime, fusedTime, coloration, damping, outGain, then the modes and gains.
EffectSetup ReverbStd2008(float pre_delay, float time, float coloration, float damping, float out,
                          const Reverb2008& more)
{
    EffectParams params = FloatParams({pre_delay, time, coloration, damping});
    PutReverb2008(params, kReverbStd2008Words, out, more);

    return Fixed(0, EffectType::kReverbStd2008, params);
}

// The sounds of `archive` whose names `matches` accepts.
template <typename Matches>
std::vector<uint32_t> SoundsWhere(const rsar::SoundArchive& archive, Matches matches)
{
    std::vector<uint32_t> sounds;
    for (uint32_t i = 0; i < archive.Sounds().size(); i++)
    {
        if (matches(archive.Sounds()[i].name))
        {
            sounds.push_back(i);
        }
    }

    return sounds;
}

// The sounds of `archive` with one of `names`.
std::vector<uint32_t> SoundsNamed(const rsar::SoundArchive& archive, std::initializer_list<std::string_view> names)
{
    const auto is_named = [names](const std::string& sound)
    {
        return std::find(names.begin(), names.end(), sound) != names.end();
    };
    return SoundsWhere(archive, is_named);
}

// The file name of the archive at `path`, in lower case.
std::string ArchiveFileName(const std::string& path)
{
    const std::size_t slash = path.find_last_of("/\\");
    return xsflib::AsciiLower(slash == std::string::npos ? path : path.substr(slash + 1));
}

// The effect variant that plays `variant` of sound `sound`. The variant's name is its state after a space.
EffectVariant TrackVariantOf(uint32_t sound, const TrackVariant& variant)
{
    Arrangement arrangement;
    arrangement.tracks = variant.tracks;
    arrangement.tempo_ratio = variant.tempo_ratio;

    return {.name = " " + std::string(variant.state),
            .sounds = {sound},
            .setups = {},
            .sends = {},
            .arrangement = arrangement};
}

// Adds to `found` what a game sets up for the sounds of `archive` that the tables name, in the order of the sounds:
// the tracks that each sound starts with, its variants and the values of its variables.
void AddSoundSetups(const rsar::SoundArchive& archive, std::span<const StartTracks> starts,
                    std::span<const TrackVariant> variants, std::span<const StartVariable> values,
                    ArchiveEffects& found)
{
    for (uint32_t i = 0; i < archive.Sounds().size(); i++)
    {
        const std::string& sound = archive.Sounds()[i].name;
        for (const StartTracks& start : starts)
        {
            if (sound == start.sound)
            {
                found.tracks.push_back({i, start.tracks});
            }
        }

        for (const TrackVariant& variant : variants)
        {
            if (sound == variant.sound)
            {
                found.variants.push_back(TrackVariantOf(i, variant));
            }
        }

        std::map<int, int16_t> written;
        for (const StartVariable& value : values)
        {
            if (sound == value.sound)
            {
                written[value.variable] = value.value;
            }
        }

        if (!written.empty())
        {
            found.variables.push_back({.sound = i, .variables = std::move(written)});
        }
    }
}

// The Photo Channel 1.1, the Forecast Channel and the News Channel share a sound manager. As each channel starts, the
// sound manager puts FxReverbHi on bus C with preDelayTime 0.1, fusedTime 2.1, coloration 0.6, damping 0.4, crossTalk
// 0.1 and outGain 0.2 (AppendEffect is called at 0x80048a0c in the Photo Channel 1.1, 0x80041b60 in the Forecast
// Channel and 0x8004ee00 in the News Channel). Nothing changes the reverb later. The music sends to bus C from its
// sequences. The sound manager also puts an effect that the channel defines on bus B. That effect starts off. Nothing
// sends to bus B. Only the Photo Channel turns it on. While a photo with a mood is shown, the music of the photos
// (BGM_MAIN and BGM_MAIN_KEIJI) moves from the main mix and bus C to bus B (0x80049614). Both pieces also play without
// a mood. Their plain rips play the channel as it starts, with nothing on bus B. Each piece also rips once with each
// mood.
constexpr float kChannelPreDelay = 0.1f;
constexpr float kChannelTime = 2.1f;
constexpr float kChannelColoration = 0.6f;
constexpr float kChannelDamping = 0.4f;
constexpr float kChannelCrosstalk = 0.1f;
constexpr float kChannelOut = 0.2f;

// The modes that the Photo Channel's moods 1 to 4 set (0x800212c8).
constexpr std::array<uint32_t, 4> kMoodModes = {1, 4, 3, 2};

// The variants of the Photo Channel's pieces with a mood. A photo's record gives its mood at +0x18c. While the photo is
// shown with BGM_MAIN or BGM_MAIN_KEIJI, 0x80020d64 turns the effect on bus B on. 0x8002123c sets the mood's mode.
// 0x80049614 sets the music's main send to -1, its send to bus C to -1 and its send to bus B to 1. The music then plays
// through the effect alone.
std::vector<EffectVariant> PhotoMoods(const rsar::SoundArchive& archive)
{
    const std::vector<uint32_t> photos = SoundsNamed(archive, {"BGM_MAIN", "BGM_MAIN_KEIJI"});
    std::vector<EffectVariant> moods;
    for (std::size_t mood = 0; mood < kMoodModes.size(); mood++)
    {
        EffectSetup effect = Fixed(1, EffectType::kPhotoMood, {kMoodModes[mood]});
        effect.sounds = photos;
        EffectVariant variant{
            .name = " mood " + std::to_string(mood + 1), .sounds = photos, .setups = {effect}, .sends = {}};
        for (const uint32_t sound : photos)
        {
            variant.sends.push_back({sound, kMainSendBus, -1.0f});
            variant.sends.push_back({sound, 2, -1.0f});
            variant.sends.push_back({sound, 1, 1.0f});
        }

        moods.push_back(variant);
    }

    return moods;
}

// The older FxReverbHi of the Forecast Channel and the News Channel, for the channel's archive.
ArchiveEffects OlderChannelEffects(const std::string& name, const char* archive_name)
{
    ArchiveEffects found;
    if (name == archive_name)
    {
        found.setups = {Fixed(2, EffectType::kReverbHi,
                              FloatParams({kChannelPreDelay, kChannelTime, kChannelColoration, kChannelDamping,
                                           kChannelCrosstalk, kChannelOut}))};
    }

    return found;
}

// The effects of preset `preset` of Pokémon Rumble, from 1 to 9. 0x80125660 sets a preset up from the table at
// 0x803b4120, 0x74 bytes for each preset. 0x80125360 fills the table. Every preset puts the standard reverb of 2008 on
// bus A. Presets 1, 2 and 8 have the longer reverb. Presets 2 to 9 add FxDelay of 2009 on bus B. Presets 4, 5, 6 and 9
// add FxChorus of 2009 on bus C.
std::vector<EffectSetup> PokemonRumblePreset(uint32_t preset)
{
    const bool longer = preset == 1 || preset == 2 || preset == 8;
    std::vector<EffectSetup> setups = {longer
                                           ? ReverbStd2008(0.02f, 3.0f, 0.6f, 0.4f, 1.0f, {5, 0.15f, 0, 0.0f, 1.0f})
                                           : ReverbStd2008(0.02f, 2.5f, 0.6f, 0.2f, 1.0f, {5, 0.15f, 4, 0.0f, 1.0f})};

    // The delays in ms and the feedbacks of presets 2 to 9. Each delay has an outGain of 1, a maxDelay of 500 ms and an
    // lpf of 1.
    static constexpr std::array<float, 8> kDelays = {176.47f, 166.66f, 176.47f, 222.22f,
                                                     300.0f,  437.5f,  437.5f,  273.0f};
    static constexpr std::array<float, 8> kFeedbacks = {0.4f, 0.4f, 0.4f, 0.8f, 0.8f, 0.4f, 0.4f, 0.6f};
    if (preset >= 2)
    {
        const float delay = kDelays[preset - 2];
        const float feedback = kFeedbacks[preset - 2];
        setups.push_back(Fixed(1, EffectType::kDelay2009, FloatParams({delay, feedback, 1.0f, 500.0f, 1.0f})));
    }

    // The chorus: delayTime 0.8 ms, depth 0.9, rate 0.5 Hz, feedback 0.9 and outGain 1.
    if (preset == 4 || preset == 5 || preset == 6 || preset == 9)
    {
        setups.push_back(Fixed(2, EffectType::kChorus2009, FloatParams({0.8f, 0.9f, 0.5f, 0.9f, 1.0f})));
    }

    return setups;
}

// The pieces of Smooth Moves' stages (SmoothMovesStarts).
// Wario's stage.
constexpr std::array<std::string_view, 13> kSmoothMovesWario = {
    "SEQ_M_BOSS_MATCHLESS1_A", "SEQ_M_BOSS_MATCHLESS1_A_OK", "SEQ_M_BOSS_MATCHLESS1_B", "SEQ_M_BOSS_MATCHLESS1_B_OK",
    "SEQ_M_PETIT_BARBER1",     "SEQ_M_PETIT_FENCING1",       "SEQ_M_PETIT_MASTER1",     "SEQ_M_PETIT_MATCHLESS1",
    "SEQ_M_PETIT_MONSTER1",    "SEQ_M_PETIT_NOSE1",          "SEQ_M_PETIT_PITFALL1",    "SEQ_M_PETIT_SMELLTHING1",
    "SEQ_M_PETIT_WOK1",
};

// Mona's stage.
constexpr std::array<std::string_view, 16> kSmoothMovesMona = {
    "SEQ_M_BOSS_TOILET1",      "SEQ_M_BOSS_TOILET1_OK", "SEQ_M_PETIT_BATON1",      "SEQ_M_PETIT_CLOCK1",
    "SEQ_M_PETIT_CUPBALL1",    "SEQ_M_PETIT_DRAFT1",    "SEQ_M_PETIT_FLYBEATING1", "SEQ_M_PETIT_GONDOLA1",
    "SEQ_M_PETIT_LONGRADISH1", "SEQ_M_PETIT_PANCAKE1",  "SEQ_M_PETIT_PIZZA1",      "SEQ_M_PETIT_PUPPET1",
    "SEQ_M_PETIT_RESCUE9111",  "SEQ_M_PETIT_RIBBON1",   "SEQ_M_PETIT_RUNNER1",     "SEQ_M_PETIT_TAKEIT1",
};

// Kat and Ana's stage.
constexpr std::array<std::string_view, 25> kSmoothMovesKatAna = {
    "SEQ_M_BOSS_DRIVE1",     "SEQ_M_BOSS_DRIVE1_OK", "SEQ_M_PETIT_ALLANGLE1",   "SEQ_M_PETIT_BILL1",
    "SEQ_M_PETIT_CAT1",      "SEQ_M_PETIT_COOKIE1",  "SEQ_M_PETIT_DRIVE1",      "SEQ_M_PETIT_FALSETOOTH1",
    "SEQ_M_PETIT_KATANUKI1", "SEQ_M_PETIT_LIFTING1", "SEQ_M_PETIT_PAPERPLANE1", "SEQ_M_PETIT_POLICE1",
    "SEQ_M_PETIT_PUSHING1",  "SEQ_M_PETIT_ROAST1",   "SEQ_M_PETIT_SAMISEN1",    "SEQ_M_PETIT_SAMISEN1_OK",
    "SEQ_M_PETIT_SCAN1",     "SEQ_M_PETIT_SPIT1",    "SEQ_M_PETIT_WAVE1_L1",    "SEQ_M_PETIT_WAVE1_L2",
    "SEQ_M_PETIT_WAVE1_L3",  "SEQ_M_PETIT_WAVE1_OK", "SEQ_M_PETIT_WAVE2_OK",    "SEQ_M_PETIT_WAVE3_OK",
    "SEQ_M_PETIT_WOOL1",
};

// Dribble and Spitz's stage.
constexpr std::array<std::string_view, 22> kSmoothMovesDribbleSpitz = {
    "SEQ_M_BOSS_CHONMAGEACTION1_A",
    "SEQ_M_BOSS_CHONMAGEACTION1_A_OK",
    "SEQ_M_BOSS_CHONMAGEACTION1_B",
    "SEQ_M_BOSS_CHONMAGEACTION1_B_OK",
    "SEQ_M_PETIT_ARMWRESTLING1",
    "SEQ_M_PETIT_ARMWRESTLING1_OK",
    "SEQ_M_PETIT_BELL1",
    "SEQ_M_PETIT_CLIPPER1",
    "SEQ_M_PETIT_EAT1",
    "SEQ_M_PETIT_EAT1_OK",
    "SEQ_M_PETIT_MAINDISH1",
    "SEQ_M_PETIT_MAINDISH21",
    "SEQ_M_PETIT_PENLIGHT1",
    "SEQ_M_PETIT_PINGPONG1",
    "SEQ_M_PETIT_SERVING1",
    "SEQ_M_PETIT_SIDETHROW1",
    "SEQ_M_PETIT_SPRAY1",
    "SEQ_M_PETIT_SPRING1",
    "SEQ_M_PETIT_SWEEPING1",
    "SEQ_M_PETIT_UFO1",
    "SEQ_M_PETIT_UMBRELLACAT1",
    "SEQ_M_PETIT_ZAZEN1",
};

// Orbulon's stage.
constexpr std::array<std::string_view, 25> kSmoothMovesOrbulon = {
    "SEQ_M_BOSS_BOXING1",      "SEQ_M_BOSS_BOXING1_OK",    "SEQ_M_PETIT_BICYCLE1",        "SEQ_M_PETIT_BRIDGE1",
    "SEQ_M_PETIT_CLOSE1",      "SEQ_M_PETIT_CLOSE1_OK",    "SEQ_M_PETIT_FLAG1",           "SEQ_M_PETIT_FLAG1_OK",
    "SEQ_M_PETIT_FLOG1",       "SEQ_M_PETIT_FLOG1_OK",     "SEQ_M_PETIT_FROG1",           "SEQ_M_PETIT_HELP1",
    "SEQ_M_PETIT_HELP1_OK",    "SEQ_M_PETIT_KILLERSHOT1",  "SEQ_M_PETIT_LADDER1",         "SEQ_M_PETIT_MARACAS1",
    "SEQ_M_PETIT_MARACAS1_OK", "SEQ_M_PETIT_MONKEYDANCE1", "SEQ_M_PETIT_MONKEYDANCE1_OK", "SEQ_M_PETIT_ROWER1",
    "SEQ_M_PETIT_SCISSORS1",   "SEQ_M_PETIT_SCISSORS1_OK", "SEQ_M_PETIT_STRONGBOX1",      "SEQ_M_PETIT_STRONGBOX1_OK",
    "SEQ_M_PETIT_WATCH1",
};

// Ashley's stage.
constexpr std::array<std::string_view, 20> kSmoothMovesAshley = {
    "SEQ_M_BOSS_BURGER1",        "SEQ_M_BOSS_BURGER1_OK", "SEQ_M_PETIT_BELL2",      "SEQ_M_PETIT_BILLIARDS1",
    "SEQ_M_PETIT_BOTTLEOPENER1", "SEQ_M_PETIT_CARD1",     "SEQ_M_PETIT_CHAMPAGNE1", "SEQ_M_PETIT_DICE1",
    "SEQ_M_PETIT_GEARCHANGE1",   "SEQ_M_PETIT_GRATER1",   "SEQ_M_PETIT_HULAHOOP1",  "SEQ_M_PETIT_IGNITION1",
    "SEQ_M_PETIT_KINGSKIPPING1", "SEQ_M_PETIT_LINEUP1",   "SEQ_M_PETIT_SCULPTURE1", "SEQ_M_PETIT_SHOOTING1",
    "SEQ_M_PETIT_STEALER1",      "SEQ_M_PETIT_STIR1",     "SEQ_M_PETIT_UMBRELLA1",  "SEQ_M_PETIT_WORD1",
};

// The stages of Young Cricket, Penny, 9-Volt and Tiny Wario, in that order.
constexpr std::array<std::string_view, 144> kSmoothMovesDry = {
    "SEQ_M_BOSS_BLOCK1",
    "SEQ_M_BOSS_BLOCK1_OK",
    "SEQ_M_PETIT_BALLHOLE1",
    "SEQ_M_PETIT_BRAVE1",
    "SEQ_M_PETIT_BROOM1",
    "SEQ_M_PETIT_BROOM1_OK",
    "SEQ_M_PETIT_CASTANETS1_A_OK",
    "SEQ_M_PETIT_CASTANETS1_B_OK",
    "SEQ_M_PETIT_CASTANETS1_L1",
    "SEQ_M_PETIT_CASTANETS1_L1A",
    "SEQ_M_PETIT_CASTANETS1_L1B",
    "SEQ_M_PETIT_CASTANETS1_L2",
    "SEQ_M_PETIT_CASTANETS1_L2A",
    "SEQ_M_PETIT_CASTANETS1_L2A_US",
    "SEQ_M_PETIT_CASTANETS1_L3",
    "SEQ_M_PETIT_CASTANETS1_L3A",
    "SEQ_M_PETIT_CASTANETS1_L3B",
    "SEQ_M_PETIT_CASTANETS3_OK",
    "SEQ_M_PETIT_CURLING1",
    "SEQ_M_PETIT_DISHWASHER1",
    "SEQ_M_PETIT_EYEBEAM1",
    "SEQ_M_PETIT_HANDPLANE1",
    "SEQ_M_PETIT_SAW1",
    "SEQ_M_PETIT_STICK1",
    "SEQ_M_PETIT_STICK1_OK",
    "SEQ_M_PETIT_TRUNK1",
    "SEQ_M_PETIT_TWIDDLE1",
    "SEQ_M_PETIT_VOLLEY1",
    "SEQ_M_PETIT_YESNO1",
    "SEQ_M_BOSS_ESCAPE1",
    "SEQ_M_BOSS_ESCAPE1_A",
    "SEQ_M_BOSS_ESCAPE1_A_OK",
    "SEQ_M_BOSS_ESCAPE1_B",
    "SEQ_M_BOSS_ESCAPE1_B_OK",
    "SEQ_M_PETIT_AIRHOCKEY1",
    "SEQ_M_PETIT_CANOPENER1",
    "SEQ_M_PETIT_GASSTOVE1",
    "SEQ_M_PETIT_GLASS1",
    "SEQ_M_PETIT_GRIND1",
    "SEQ_M_PETIT_HAMMER1",
    "SEQ_M_PETIT_HAMMER1_OK",
    "SEQ_M_PETIT_INTERVIEW1",
    "SEQ_M_PETIT_SHREDDER1",
    "SEQ_M_PETIT_THERMOMETER1",
    "SEQ_M_PETIT_THROWINGKNIFE1",
    "SEQ_M_PETIT_TUNING2",
    "SEQ_M_PETIT_ZIP1",
    "SEQ_M_BOSS_STARFOX_BOSS1",
    "SEQ_M_BOSS_STARFOX_BOSS1_old",
    "SEQ_M_BOSS_STARFOX_CLEAR1",
    "SEQ_M_BOSS_STARFOX_CORNERIA1",
    "SEQ_M_BOSS_STARFOX_CORNERIA1_old",
    "SEQ_M_BOSS_STARFOX_L1",
    "SEQ_M_BOSS_STARFOX_L1_BOSS",
    "SEQ_M_BOSS_STARFOX_L2",
    "SEQ_M_BOSS_STARFOX_L2_BOSS",
    "SEQ_M_BOSS_STARFOX_L3",
    "SEQ_M_BOSS_STARFOX_L3_BOSS",
    "SEQ_M_BOSS_STARFOX_PLAYERDOWN1",
    "SEQ_M_BOSS_STARFOX_SECTERX1",
    "SEQ_M_BOSS_STARFOX_SECTERX1_old",
    "SEQ_M_BOSS_STARFOX_TITANIA1",
    "SEQ_M_BOSS_STARFOX_TITANIA1_old",
    "SEQ_M_PETIT_AGBMIW2_L1",
    "SEQ_M_PETIT_AGBMIW2_L2",
    "SEQ_M_PETIT_AGBMIW2_L3",
    "SEQ_M_PETIT_BRAINTRAINING1",
    "SEQ_M_PETIT_CLUCLULAND1",
    "SEQ_M_PETIT_CLUCLULAND1_OK",
    "SEQ_M_PETIT_CONDUCTOR1_A",
    "SEQ_M_PETIT_CONDUCTOR1_B",
    "SEQ_M_PETIT_CONDUCTOR1_C",
    "SEQ_M_PETIT_CONDUCTOR1_D",
    "SEQ_M_PETIT_CONDUCTOR1_E",
    "SEQ_M_PETIT_CONDUCTOR1_F",
    "SEQ_M_PETIT_CONDUCTOR1_F_1",
    "SEQ_M_PETIT_CONDUCTOR2_A",
    "SEQ_M_PETIT_CONDUCTOR2_B",
    "SEQ_M_PETIT_CONDUCTOR2_C",
    "SEQ_M_PETIT_CONDUCTOR3_A",
    "SEQ_M_PETIT_CONDUCTOR3_B",
    "SEQ_M_PETIT_CONDUCTOR3_C",
    "SEQ_M_PETIT_CONDUCTOR3_D",
    "SEQ_M_PETIT_CONTROLLER1",
    "SEQ_M_PETIT_C_METROID1",
    "SEQ_M_PETIT_FAMICOM1",
    "SEQ_M_PETIT_FIRE1",
    "SEQ_M_PETIT_FIRE_L1",
    "SEQ_M_PETIT_FIRE_L2",
    "SEQ_M_PETIT_FIRE_L3",
    "SEQ_M_PETIT_FISHING1",
    "SEQ_M_PETIT_METROID1",
    "SEQ_M_PETIT_METROID1_OK",
    "SEQ_M_PETIT_N64_ZELDA1_OK",
    "SEQ_M_PETIT_NINTENDOGS1",
    "SEQ_M_PETIT_OCARINA1",
    "SEQ_M_PETIT_OCTOPUS1",
    "SEQ_M_PETIT_PIKMIN1",
    "SEQ_M_PETIT_PIKMIN_OK",
    "SEQ_M_PETIT_PUNCHOUT1",
    "SEQ_M_PETIT_SIEVE1",
    "SEQ_M_PETIT_TAKT1",
    "SEQ_M_PETIT_TAKT_L1",
    "SEQ_M_PETIT_TAKT_L2",
    "SEQ_M_PETIT_TAKT_L3",
    "SEQ_M_PETIT_TENCOIN1",
    "SEQ_M_PETIT_TVGAME6",
    "SEQ_M_PETIT_TVGAME61",
    "SEQ_M_PETIT_WARIOLAND1",
    "SEQ_M_PETIT_WARIOLAND2",
    "SEQ_M_BOSS_DANCING1",
    "SEQ_M_BOSS_DANCING1_BUNKATU1",
    "SEQ_M_BOSS_DANCING1_BUNKATU2",
    "SEQ_M_BOSS_DANCING1_BUNKATU3",
    "SEQ_M_BOSS_DANCING1_BUNKATU4",
    "SEQ_M_BOSS_DANCING1_BUNKATU5",
    "SEQ_M_BOSS_DANCING1_BUNKATU6",
    "SEQ_M_BOSS_DANCING1_BUNKATU7",
    "SEQ_M_BOSS_DANCING1_BUNKATU8",
    "SEQ_M_BOSS_DANCING1_BUNKATU9",
    "SEQ_M_BOSS_DANCING1_OK",
    "SEQ_M_BOSS_DANCING1_SHORT",
    "SEQ_M_PETIT_ALWAYS1",
    "SEQ_M_PETIT_ALWAYS1_OK",
    "SEQ_M_PETIT_AUSCULTATION1",
    "SEQ_M_PETIT_AUSCULTATION1_OK",
    "SEQ_M_PETIT_BALL1",
    "SEQ_M_PETIT_BOW1",
    "SEQ_M_PETIT_BOWLING1",
    "SEQ_M_PETIT_HUNTING1",
    "SEQ_M_PETIT_KNOCK1",
    "SEQ_M_PETIT_MONEYHUNTER1",
    "SEQ_M_PETIT_MUSCLE1",
    "SEQ_M_PETIT_MUSCLE1_OK",
    "SEQ_M_PETIT_PAPERSUMO1",
    "SEQ_M_PETIT_RECYCLE1",
    "SEQ_M_PETIT_RING1",
    "SEQ_M_PETIT_RING1_OK",
    "SEQ_M_PETIT_SLAP1",
    "SEQ_M_PETIT_SLAP1_OK",
    "SEQ_M_PETIT_STENCH1",
    "SEQ_M_PETIT_SWORD1",
    "SEQ_M_PETIT_WAIST1",
    "SEQ_M_PETIT_WAIST1_OK",
};

constexpr std::array<SmoothMovesStart, 9> kSmoothMovesStarts = {{
    {.stage = "Wario", .value = 1, .pieces = kSmoothMovesWario},
    {.stage = "Mona", .value = 1, .pieces = kSmoothMovesMona},
    {.stage = "Kat and Ana", .value = 1, .pieces = kSmoothMovesKatAna},
    {.stage = "Dribble and Spitz", .value = 1, .pieces = kSmoothMovesDribbleSpitz},
    {.stage = "Dribble and Spitz's songs", .value = 1, .prefix = "SEQ_M_PETIT_DRIBBLE_SONG_"},
    {.stage = "Orbulon", .value = 1, .pieces = kSmoothMovesOrbulon},
    {.stage = "Ashley", .value = 4, .pieces = kSmoothMovesAshley},
    {.stage = "Young Cricket, Penny, 9-Volt and Tiny Wario", .pieces = kSmoothMovesDry},
    {.stage = "Dr. Crygor", .prefix = "SEQ_M_PETIT_CRYGOR_GAME"},
}};

// Whether the piece named `sound` is in the set `start`.
bool InSet(const SmoothMovesStart& start, std::string_view sound)
{
    return std::ranges::find(start.pieces, sound) != start.pieces.end() ||
           (!start.prefix.empty() && sound.starts_with(start.prefix));
}

// The releases with effects, by the SHA-1 of their main.dol. Each European release, and the Japanese release of Smooth
// Moves, runs the code and data that the USA release's table cites at moved addresses.
struct KnownGame
{
    std::string_view dol_sha1;
    KnownRelease release;
    GameEffects effects;
};

constexpr std::array<KnownGame, 19> kKnownGames = {{
    {kWiiSportsSha1, KnownRelease::kWiiSports, WiiSportsEffects},
    {kWiiSportsEuropeSha1, KnownRelease::kWiiSportsEurope, WiiSportsEffects},
    {kWiiPlaySha1, KnownRelease::kWiiPlay, WiiPlayEffects},
    {kWiiPlayEuropeSha1, KnownRelease::kWiiPlayEurope, WiiPlayEffects},
    {kSmoothMovesSha1, KnownRelease::kSmoothMoves, SmoothMovesEffects},
    {kSmoothMovesEuropeSha1, KnownRelease::kSmoothMovesEurope, SmoothMovesEffects},
    {kSmoothMovesJapanSha1, KnownRelease::kSmoothMovesJapan, SmoothMovesEffects},
    {kCityFolkSha1, KnownRelease::kCityFolk, CityFolkEffects},
    {kCityFolkEuropeSha1, KnownRelease::kCityFolkEurope, CityFolkEffects},
    {kMarioKartSha1, KnownRelease::kMarioKart, MarioKartEffects},
    {kMarioKartEuropeSha1, KnownRelease::kMarioKartEurope, MarioKartEffects},
    {kWiiMusicSha1, KnownRelease::kWiiMusic, WiiMusicEffects},
    {kWiiMusicEuropeSha1, KnownRelease::kWiiMusicEurope, WiiMusicEffects},
    {kWiiShopChannelSha1, KnownRelease::kWiiShopChannel, WiiShopChannelEffects},
    {kMiiChannelSha1, KnownRelease::kMiiChannel, MiiChannelEffects},
    {kPhotoChannelSha1, KnownRelease::kPhotoChannel, PhotoChannelEffects},
    {kForecastChannelSha1, KnownRelease::kForecastChannel, ForecastChannelEffects},
    {kNewsChannelSha1, KnownRelease::kNewsChannel, NewsChannelEffects},
    {kPokemonRumbleSha1, KnownRelease::kPokemonRumble, PokemonRumbleEffects},
}};

} // namespace

// The effects of Wii Sports. The menus have NW4R SND's default reverb on bus A (RPSndAudioMgr::setDefaultFx,
// 0x801b6d00, with the parameters at 0x8037ae68). Each sport sets bus A again as its scene starts. Tennis (0x80214e40),
// baseball (0x8024e7dc) and bowling (0x803153c0) keep that reverb and add FxChorus's default on bus B. Golf
// (0x8028e664) and boxing (0x802ee324) have reverbs with other times and levels. Golf writes the wind's speed and
// direction to the variables of its wind, SE_LV_Wind. The rip plays a speed of 8, the middle of the speeds that sound,
// and direction 0 (kWiiSportsWind).
ArchiveEffects WiiSportsEffects(const std::string& name, const rsar::SoundArchive& archive)
{
    ArchiveEffects found;
    const EffectSetup menu = ReverbHi(0.02f, 3.0f, 0.6f, 0.4f, 0.1f, 1.0f);
    if (name == "rp_common_sports.brsar")
    {
        found.setups = {menu};
    }
    else if (name == "rp_tns_sound.brsar" || name == "rp_bsb_sound.brsar" || name == "rp_bow_sound.brsar")
    {
        found.setups = {menu, DefaultChorus(1)};
    }
    else if (name == "rp_gol_sound.brsar")
    {
        found.setups = {ReverbHi(0.02f, 1.2f, 0.6f, 0.4f, 0.1f, 0.7f)};
        AddSoundSetups(archive, {}, {}, kWiiSportsWind, found);
    }
    else if (name == "rp_box_sound.brsar")
    {
        found.setups = {ReverbHi(0.02f, 2.2f, 0.6f, 0.4f, 0.1f, 0.5f)};
    }

    return found;
}

// The effects of Wii Play. Every scene has the same effects (setDefaultFx, 0x801b3588, with the parameters at
// 0x803182c0): a reverb on bus A, a chorus on bus B and a delay on bus C. Six minigames also change the tracks of their
// music as a game goes on. A rip plays the tracks that sound as the music starts (kWiiPlayStarts). The piece also
// rips once with each later set of tracks (kWiiPlayVariants). The variants play at the sound's full volume, where
// Billiards halves it in its states 2 and 3. Table Tennis also sets the tempo of a rally (0x80235540). The rips play at
// the ratio of 1 that the piece starts with (0x80235978).
ArchiveEffects WiiPlayEffects(const std::string& name, const rsar::SoundArchive& archive)
{
    ArchiveEffects found;
    if (!name.starts_with("rp_"))
    {
        return found;
    }

    found.setups = {ReverbHi(0.03f, 1.5f, 0.0f, 0.1f, 0.2f, 0.5f),
                    Fixed(1, EffectType::kChorus, FloatParams({5.0f, 1.0f, 0.6f})),
                    Fixed(2, EffectType::kDelay, FloatParams({40.0f, 0.0f, 0.6f}))};
    AddSoundSetups(archive, kWiiPlayStarts, kWiiPlayVariants, {}, found);

    return found;
}

// The effects of WarioWare: Smooth Moves. The start-up of the sound object (0x80100198) puts a delay on bus B
// (parameters at 0x804da1e4) and a chorus on bus C (0x804da25c). The music's variables pick bus A's reverb from the 10
// rows at 0x804da11c: preDelay, time, coloration, damping and mix.
//
// Bus A keeps the reverb of the last piece of music that gave variable 0 a value. A sequence's variables start at -1
// (0x800e58c8). A value of -1 leaves the bus as it is (0x80100e40). The opening of each stage and the music between its
// microgames pick a row or clear the bus. The microgames' music picks nothing. Dribble and Spitz's stage plays their
// songs between its microgames (CStageDribble, 0x8016b6f4). The songs pick nothing either. In the game, each of these
// pieces plays through its stage's reverb. A rip of such a piece plays the reverb of the stage that plays it first in
// the story. For every microgame, that's the stage of its character: bits 0 to 9 of the flags at +0xc of its record in
// the table at 0x804dd970. Each character's boss ends that character's stage. The stage switch's table at 0x80547568
// gives each stage's setup. The setups give the lists of microgames. The remix stages of Jimmy T., Jimmy P., Tiny Wario
// and Dr. Crygor play some of the microgames again later. The openings of the stages of Wario, Mona, Kat and Ana,
// Dribble and Spitz and Orbulon give variable 0 the value 1: the first row. Ashley's gives 4: the fourth row. The
// stages of Young Cricket, Penny, 9-Volt and Tiny Wario clear the bus. Their pieces play without the reverb. The pieces
// of each stage are a set of SmoothMovesStarts.
ArchiveEffects SmoothMovesEffects(const std::string& name, const rsar::SoundArchive& archive)
{
    ArchiveEffects found;
    if (name == "sound_data_jp.brsar")
    {
        EffectSetup reverb;
        reverb.type = EffectType::kReverbStd;
        reverb.presets = {FloatParams({0.02f, 3.0f, 0.6f, 0.4f, 0.25f}), FloatParams({0.02f, 1.5f, 0.6f, 0.4f, 0.25f}),
                          FloatParams({0.02f, 3.0f, 0.6f, 0.4f, 0.25f}), FloatParams({0.03f, 3.0f, 0.5f, 0.4f, 0.5f}),
                          FloatParams({0.02f, 1.5f, 0.6f, 0.4f, 0.25f}), FloatParams({0.03f, 2.0f, 0.6f, 0.4f, 0.3f}),
                          FloatParams({0.08f, 3.0f, 0.6f, 0.4f, 0.25f}), FloatParams({0.04f, 3.0f, 0.6f, 0.4f, 0.25f}),
                          FloatParams({0.04f, 3.0f, 0.6f, 0.4f, 0.25f}), FloatParams({0.08f, 3.0f, 0.6f, 0.4f, 0.25f})};
        for (uint32_t i = 0; i < archive.Sounds().size(); i++)
        {
            if (rsar::IsMusic(archive, i))
            {
                reverb.sounds.push_back(i);
            }
        }

        // The pieces that play first in each stage whose opening gives variable 0 a row. A piece of a stage that clears
        // the bus picks nothing, and the bus stays without the reverb.
        for (const SmoothMovesStart& start : kSmoothMovesStarts)
        {
            if (start.value < 1)
            {
                continue;
            }

            const auto in_set = [&start](const std::string& sound)
            {
                return InSet(start, sound);
            };
            for (const uint32_t sound : SoundsWhere(archive, in_set))
            {
                found.variables.push_back({.sound = sound, .variables = {{0, start.value}}});
            }
        }

        found.setups = {Fixed(1, EffectType::kDelay, FloatParams({160.0f, 0.4f, 1.0f})),
                        Fixed(2, EffectType::kChorus, FloatParams({10.0f, 0.5f, 1.0f})), reverb};
    }

    return found;
}

// What Animal Crossing: City Folk sets up for its sounds. The sound object's start-up (0x801ce58c) puts FxReverbHi on
// bus A with the parameters of 2008: those of the older builds, then earlyMode, preDelayTimeMax, fusedMode, earlyGain
// and fusedGain. The start of the music (0x801cbbbc) sends 0.25 of the outdoor and town music to bus A, and 0.28 of
// K.K. Slider's songs.
//
// The outdoor and town music and BGM_MUSEUM play some of their tracks (kCityFolkPieces). A rip plays the tracks
// that the game starts each piece with (kCityFolkStarts). The piece also rips once more in each arrangement
// that the game gives it later (kCityFolkVariants): the outdoor and town music in rain and in snow, and
// BGM_MUSEUM in each arrangement that a stage gives it. The rips follow the order of the tables.
ArchiveEffects CityFolkEffects(const std::string& name, const rsar::SoundArchive& archive)
{
    ArchiveEffects found;
    if (name != "rv_forest.brsar")
    {
        return found;
    }

    found.setups = {ReverbHi2008(0.01f, 0.5f, 0.6f, 0.4f, 0.1f, 1.0f, {4, 0.05f, 2, 0.3f, 0.3f})};
    for (const WeatherTracks& piece : kCityFolkPieces)
    {
        if (const std::optional<uint32_t> sound = archive.FindSound(std::string(piece.sound)))
        {
            found.sends.push_back({*sound, 0, kCityFolkMusicSend});
        }
    }

    const auto is_song = [](const std::string& sound)
    {
        return sound.starts_with(kCityFolkSongPrefix);
    };
    for (const uint32_t sound : SoundsWhere(archive, is_song))
    {
        found.sends.push_back({sound, 0, kCityFolkSongSend});
    }

    for (const StartTracks& start : kCityFolkStarts)
    {
        if (const std::optional<uint32_t> sound = archive.FindSound(std::string(start.sound)))
        {
            found.tracks.push_back({*sound, start.tracks});
        }
    }

    for (const TrackVariant& variant : kCityFolkVariants)
    {
        if (const std::optional<uint32_t> sound = archive.FindSound(std::string(variant.sound)))
        {
            found.variants.push_back(TrackVariantOf(*sound, variant));
        }
    }

    return found;
}

// The effects of Mario Kart Wii. Only bus A has an effect: the standard reverb of 2008 that AudioFx::create
// (0x802119f4) makes for type 4. As each scene starts, code in the game's REL module sets it up from one set of
// parameters. A race picks the set by course (.text + 0x2027dc). Mushroom Gorge and the N64 courses Mario Raceway,
// Sherbet Land and DK's Jungle Parkway get a shorter pre-delay and less damping. The names of their sounds start with
// SE_CN_KNK_, SE_CR_64M_, SE_CR_64S_ and SE_CR_64D_. A menu picks the set by the sound type of its section (.text +
// 0x2021c0). The type is the group of the section's music. SEQ_O_SELECT_CH (group 2) and SEQ_O_EARTH (group 3) get a
// lower outGain. SEQ_O_RANKING_CH (group 4) gets another reverb. Other sounds get the set as it is. Only six of the
// archive's sequences send anything to bus A: these three, SEQ_O_OPTION_CH and two sounds of Sherbet Land.
//
// Two pieces of the menus' music play some of their tracks (kMarioKartStarts). A rip plays state 0 of each.
// Each piece rips once more in each other state (kMarioKartVariants). In SEQ_O_SELECT's states 1 and 2, track 0
// plays at 0.93 of its volume. An arrangement holds no volume, and the variants play the track 0.63 dB louder. Seven
// sound effects read their variable 0. A rip plays the value of the effect's first play (kMarioKartValues).
ArchiveEffects MarioKartEffects(const std::string& name, const rsar::SoundArchive& archive)
{
    if (name != "revo_kart.brsar")
    {
        return {};
    }

    ArchiveEffects found;
    const auto is_course_sound = [](const std::string& sound)
    {
        return sound.starts_with("SE_CN_KNK_") || sound.starts_with("SE_CR_64M_") || sound.starts_with("SE_CR_64S_") ||
               sound.starts_with("SE_CR_64D_");
    };

    EffectSetup courses = ReverbStd2008(0.015f, 3.0f, 0.6f, 0.35f, 1.0f, {5, 0.02f, 5, 0.0f, 1.0f});
    courses.sounds = SoundsWhere(archive, is_course_sound);
    EffectSetup menus = ReverbStd2008(0.02f, 3.0f, 0.6f, 0.4f, 0.73f, {5, 0.02f, 0, 0.0f, 1.0f});
    menus.sounds = SoundsNamed(archive, {"SEQ_O_SELECT_CH", "SEQ_O_EARTH"});
    EffectSetup ranking = ReverbStd2008(0.025f, 1.5f, 0.5f, 0.5f, 1.0f, {5, 0.025f, 0, 0.0f, 0.5f});
    ranking.sounds = SoundsNamed(archive, {"SEQ_O_RANKING_CH"});
    found.setups = {ReverbStd2008(0.02f, 3.0f, 0.6f, 0.4f, 1.0f, {5, 0.02f, 0, 0.0f, 1.0f}), courses, menus, ranking};
    AddSoundSetups(archive, kMarioKartStarts, kMarioKartVariants, kMarioKartValues, found);

    return found;
}

// The effects of Wii Music. Each scene sets the buses from a row of the table at 0x8059f978 (0x803cddc0). In every
// scene but Mii Maestro's, bus A has the standard reverb of 2008 with row 0 of the parameters at 0x8059fe20. Mii
// Maestro has FxReverbHi with row 2 of the parameters at 0x8059fd58. The names of its sounds start with RP_OCS_. The
// game sets the longest pre-delay of both to 0.09 (0x803cdfb4). Some scenes put a reverb on bus B too. No sequence
// sends anything to bus B there. The game sets sends on the instruments of a jam session by stage. A rip has no
// stage and leaves those sends out.
//
// The main menu and Pitch Perfect play some of the tracks of their music (kWiiMusicStarts). A rip plays the
// tracks of the menu's state 0, at full volume, and those of Pitch Perfect's lowest levels. Each piece also rips once
// with each other set of tracks (kWiiMusicVariants). Pitch Perfect's phrases and the jingles of its pictures
// send 0.2 to bus A (kPitchPerfectSend).
ArchiveEffects WiiMusicEffects(const std::string& name, const rsar::SoundArchive& archive)
{
    if (!name.starts_with("rp_"))
    {
        return {};
    }

    ArchiveEffects found;
    const auto is_orchestra_sound = [](const std::string& sound)
    {
        return sound.starts_with("RP_OCS_");
    };

    EffectSetup orchestra = ReverbHi2008(0.02f, 1.2f, 0.5f, 0.3f, 0.1f, 0.9f, {5, 0.09f, 4, 0.5f, 1.0f});
    orchestra.sounds = SoundsWhere(archive, is_orchestra_sound);
    found.setups = {ReverbStd2008(0.0f, 1.3f, 0.5f, 0.5f, 1.0f, {5, 0.09f, 4, 0.5f, 1.0f}), orchestra};

    if (name != "rp_music_sound.brsar")
    {
        return found;
    }

    for (const uint32_t sound : SoundsWhere(archive, IsPitchPerfectSendSound))
    {
        found.sends.push_back({sound, 0, kPitchPerfectSend});
    }

    AddSoundSetups(archive, kWiiMusicStarts, kWiiMusicVariants, {}, found);

    return found;
}

// The effects of the Wii Shop Channel. Its sound start-up (0x80023aa0) puts FxReverbHi of 2008 on bus A (0x80023b80)
// with the parameters that 0x800239e0 sets: no pre-delay, fusedTime 2.5, coloration 0.5, no damping or crossTalk and an
// outGain of 1. The channel clears the buses as it pauses its sounds (0x800241a0) and sets the reverb up again as they
// resume (0x80024230). It sets no send on a sound.
ArchiveEffects WiiShopChannelEffects(const std::string& name, const rsar::SoundArchive&)
{
    ArchiveEffects found;
    if (name == "iplsound.brsar")
    {
        found.setups = {ReverbHi2008(0.0f, 2.5f, 0.5f, 0.0f, 0.0f, 1.0f, {5, 0.0f, 0, 0.0f, 1.0f})};
    }

    return found;
}

// The effects of the Mii Channel. The sound object's start-up (0x80017ff4) puts FxReverbHi on bus A through EGG's
// AudioFxMgr (0x80151424). The parameters at 0x80206878 give no pre-delay, fusedTime 3, coloration 0.5, no damping or
// crossTalk and an outGain of 0.25. Each of the channel's starters of sound effects sends 0.2 of its sound to bus A.
// The music, SEQ_TMP_BGM, starts without a send. A rip plays what the channel plays from boot: every track of the
// music but 10 and 11 (kMiiChannelStarts). The music also rips once in each of its other states
// (kMiiChannelVariants). The channel also turns the music down to a volume of 0.4. An arrangement holds no
// volume. That state therefore has no rip.
ArchiveEffects MiiChannelEffects(const std::string& name, const rsar::SoundArchive& archive)
{
    ArchiveEffects found;
    if (name != "nigaoesound.brsar")
    {
        return found;
    }

    found.setups = {ReverbHi(0.0f, 3.0f, 0.5f, 0.0f, 0.0f, 0.25f)};
    for (uint32_t i = 0; i < archive.Sounds().size(); i++)
    {
        if (archive.Sounds()[i].name != kMiiChannelStarts[0].sound)
        {
            found.sends.push_back({i, 0, kMiiChannelEffectSend});
        }
    }

    AddSoundSetups(archive, kMiiChannelStarts, kMiiChannelVariants, {}, found);

    return found;
}

// The Photo Channel's NW4R SND of 2008 reads five more words. They keep the defaults that the sound manager's
// constructor gives them (0x8004b9a8). FxReverbHi::SetParam then bounds the pre-delay by preDelayTimeMax, 0.02.
ArchiveEffects PhotoChannelEffects(const std::string& name, const rsar::SoundArchive& archive)
{
    ArchiveEffects found;
    if (name == "rev_photo.brsar")
    {
        EffectSetup reverb = ReverbHi2008(kChannelPreDelay, kChannelTime, kChannelColoration, kChannelDamping,
                                          kChannelCrosstalk, kChannelOut, {5, 0.02f, 0, 0.0f, 1.0f});
        reverb.bus = 2;
        found.setups = {reverb};
        found.variants = PhotoMoods(archive);
    }

    return found;
}

ArchiveEffects ForecastChannelEffects(const std::string& name, const rsar::SoundArchive&)
{
    return OlderChannelEffects(name, "rev_wtr.brsar");
}

ArchiveEffects NewsChannelEffects(const std::string& name, const rsar::SoundArchive&)
{
    return OlderChannelEffects(name, "rev_news.brsar");
}

// The effects of Pokémon Rumble. The game's sound object (0x801e6d80) holds an FxReverbStd, an FxChorus and an FxDelay.
// As a piece of music starts (0x80125840 and 0x801258f0), the game reads the first user parameter of the piece's sound
// (0x80283ee0). If it differs from the preset that the game set up last (0x804b9084), the game clears the three buses
// at once and sets that preset up. The pieces are the sounds named BGM_*. Each gets the effects of its preset. The
// sound effects play through the effects of the music that plays with them. A rip of a sound effect plays without
// effects: the state of the game before its first piece of music.
ArchiveEffects PokemonRumbleEffects(const std::string& name, const rsar::SoundArchive& archive)
{
    if (name != "waza_p.brsar")
    {
        return {};
    }

    // One setup for each set of parameters on a bus. It lists the sounds of every preset that has it.
    ArchiveEffects found;
    for (uint32_t i = 0; i < archive.Sounds().size(); i++)
    {
        const rsar::SoundInfo& sound = archive.Sounds()[i];
        const uint32_t preset = sound.user_params[0];
        if (!sound.name.starts_with("BGM_") || preset < 1 || preset > 9)
        {
            continue;
        }

        for (EffectSetup& setup : PokemonRumblePreset(preset))
        {
            const auto same = [&setup](const EffectSetup& other)
            {
                return other.bus == setup.bus && other.type == setup.type && other.params == setup.params;
            };
            const auto listed = std::find_if(found.setups.begin(), found.setups.end(), same);
            if (listed != found.setups.end())
            {
                listed->sounds.push_back(i);
                continue;
            }

            setup.sounds = {i};
            found.setups.push_back(setup);
        }
    }

    return found;
}

std::span<const SmoothMovesStart> SmoothMovesStarts()
{
    return kSmoothMovesStarts;
}

std::optional<int16_t> SmoothMovesStartValue(std::string_view sound)
{
    for (const SmoothMovesStart& start : kSmoothMovesStarts)
    {
        if (InSet(start, sound))
        {
            return start.value;
        }
    }

    return std::nullopt;
}

std::optional<KnownRelease> KnownReleaseOf(std::string_view dol_sha1)
{
    const auto game = std::ranges::find(kKnownGames, dol_sha1, &KnownGame::dol_sha1);

    return game != kKnownGames.end() ? std::optional<KnownRelease>(game->release) : std::nullopt;
}

GameEffects GameEffectsOf(KnownRelease release)
{
    const auto game = std::ranges::find(kKnownGames, release, &KnownGame::release);

    return game != kKnownGames.end() ? game->effects : nullptr;
}

GameEffects GameEffectsOf(std::string_view dol_sha1)
{
    const std::optional<KnownRelease> release = KnownReleaseOf(dol_sha1);

    return release ? GameEffectsOf(*release) : nullptr;
}

ArchiveEffects EffectsOfArchive(GameEffects effects, const std::string& archive_path, const rsar::SoundArchive& archive)
{
    return effects != nullptr ? effects(ArchiveFileName(archive_path), archive) : ArchiveEffects{};
}

} // namespace ntdlib::rvl::snd
