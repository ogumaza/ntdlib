// SPDX-License-Identifier: MIT

// The SHA-1s of the sound archives of known Wii U games, in 40 lowercase hex digits. The lists of the games' sequence
// starts (sequence_starts.h), their stream sounds' tracks (sound_players.h) and their effects (game_effects.h) find an
// archive by its SHA-1. Each is the archive of the game's USA release.

#pragma once

#include <string_view>

namespace ntdlib::cafe::snd
{

// Animal Crossing: amiibo Festival keeps its sounds in three archives: BBQ_SOUND_ARC, BBQ_SOUND_ARC1 and Doubutsugo.
constexpr std::string_view kAmiiboFestivalSha1 = "5784acb45299369f8388246f0ba4311610c709bc";
constexpr std::string_view kAmiiboFestivalArc1Sha1 = "724d9942fa0ea684839a3de269878e11b206a135";
constexpr std::string_view kAmiiboFestivalDoubutsugoSha1 = "920ee74ab60f2c2111c5dfc8493621111edbee24";

// Mario Party 10 keeps its sounds in three archives: 10STARS_SOUND, 10STARS_SOUND_ARC1 and 10STARS_SOUND_LOC.
constexpr std::string_view kMarioParty10Sha1 = "00bdc6c4610830576a44b7198d25894fe87f06b9";
constexpr std::string_view kMarioParty10Arc1Sha1 = "d39414f56179c9715f99c7dcf6192e3cf47360d9";
constexpr std::string_view kMarioParty10LocSha1 = "0410638690e88fddfd60cc7d7701ebf4fc6ca598";

constexpr std::string_view kNintendoLandSha1 = "1379ab0c17a80e0c38e0c9e90aaf92e971f2c1a4"; // lunch
constexpr std::string_view kSuperMario3dWorldSha1 = "96b005771143ce5508eb0136143bde832e059ef8";
constexpr std::string_view kNewSuperMarioBrosUSha1 = "e0da277f9eed3c9fbd6dcbce09230811932d14dc";
constexpr std::string_view kWiiPartyUSha1 = "528580bb03f3fbdea2815d7fa7b355233d90d28d"; // NEXPY_SOUND_US
constexpr std::string_view kRainbowCurseSha1 = "813a15124d13b1978e7e3cb49f6648b9cb50d705";
constexpr std::string_view kGameAndWarioSha1 = "4d2c7f19370a0eea57de309b950c6af937e6e01f";

} // namespace ntdlib::cafe::snd
