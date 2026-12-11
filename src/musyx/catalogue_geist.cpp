// SPDX-License-Identifier: MIT

// The catalogue of Geist (see ntdlib/musyx/catalogue.h).

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "xsflib/ascii.h"
#include "xsflib/binary.h"
#include "xsflib/text.h"

#include "musyx/catalogue_parts.h"
#include "musyx/geist_scripts.h"
#include "ntdlib/disc/game.h"
#include "ntdlib/dol.h"
#include "ntdlib/musyx/catalogue.h"
#include "ntdlib/musyx/mmf.h"
#include "ntdlib/musyx/project.h"

namespace ntdlib::musyx::detail
{
namespace
{

// The groups whose names the start-up compares with "COMMON" (0x80346D54), in upper case.
constexpr std::string_view kCommonPrefix = "COMMON";

// The song whose song group a song takes when the table of song groups doesn't name it (0x80346CC5).
constexpr std::string_view kDefaultSong = "DEFAULT";

// The game's settings for an effect, from a record of Fear.m3d: the 2D volume and pan, and the send to the reverb.
struct EffectSettings
{
    uint32_t volume = 0;
    uint32_t pan = 0;
    uint32_t reverb = 0;
};

// The records of Fear.m3d, by effect ID. The file starts with the version, 3, and the number of records, in big-endian
// words (the loader at 0x80170B70 checks the version). Each record has nine big-endian words. The first gives the 2D
// volume, the second the 2D pan and the seventh the send to the reverb. 255 is MusyX's default. The others are the 3D
// settings. Throws FormatError if the file isn't version 3, or if it ends before its last record.
std::vector<EffectSettings> ReadM3d(std::span<const uint8_t> file)
{
    constexpr uint32_t kVersion = 3;
    constexpr std::size_t kRecord = 0x24, kVolumeWord = 0, kPanWord = 4, kReverbWord = 0x18;

    const std::span<const uint8_t> header = Part(file, 0, 8, "Fear.m3d's header");
    if (xsflib::LoadBe32(header.data()) != kVersion)
    {
        throw xsflib::FormatError("Fear.m3d isn't version 3");
    }

    const uint32_t count = xsflib::LoadBe32(header.data() + 4);
    if (count > file.size() / kRecord)
    {
        throw xsflib::FormatError("Fear.m3d's records run past the end of its file");
    }

    const std::span<const uint8_t> records = Part(file, 8, std::size_t{count} * kRecord, "Fear.m3d's records");
    std::vector<EffectSettings> settings;
    for (std::size_t i = 0; i < count; i++)
    {
        const uint8_t* record = records.data() + i * kRecord;
        settings.push_back({.volume = xsflib::LoadBe32(record + kVolumeWord),
                            .pan = xsflib::LoadBe32(record + kPanWord),
                            .reverb = xsflib::LoadBe32(record + kReverbWord)});
    }

    return settings;
}

// The groups of `mmf` that `project` holds, whose names start with `prefix` in upper case, in the order of their IDs.
std::vector<PushedGroup> GroupsStartingWith(const Mmf& mmf, const std::vector<Group>& project, std::string_view prefix)
{
    std::vector<PushedGroup> pushed;
    for (std::size_t id = 0; id < mmf.groups.size(); id++)
    {
        const auto same_id = [id](const Group& group)
        {
            return group.id == id;
        };
        if (xsflib::AsciiUpper(mmf.groups[id]).starts_with(prefix) &&
            std::any_of(project.begin(), project.end(), same_id))
        {
            pushed.push_back({.id = static_cast<uint16_t>(id)});
        }
    }

    return pushed;
}

// `first`, then the groups of `more` that it doesn't hold.
std::vector<PushedGroup> Joined(std::vector<PushedGroup> first, const std::vector<PushedGroup>& more)
{
    for (const PushedGroup& group : more)
    {
        const auto same = [&group](const PushedGroup& g)
        {
            return g.id == group.id;
        };
        if (std::none_of(first.begin(), first.end(), same))
        {
            first.push_back(group);
        }
    }

    return first;
}

// The index of the name in `names` that equals `name` in upper case, or none.
std::optional<std::size_t> IndexOf(const std::vector<std::string>& names, const std::string& name)
{
    const std::string upper = xsflib::AsciiUpper(name);
    for (std::size_t i = 0; i < names.size(); i++)
    {
        if (xsflib::AsciiUpper(names[i]) == upper)
        {
            return i;
        }
    }

    return std::nullopt;
}

// The ID of the song group of song `song` (the song load at 0x80171250): the group that the table of song groups names
// for the song, or else for the song "Default". Throws FormatError if neither has an entry, or if no group has the
// name.
uint16_t SongGroupOf(const Mmf& mmf, const std::string& song)
{
    const auto entry_for = [&mmf](std::string_view name) -> const MmfSongGroup*
    {
        for (const MmfSongGroup& entry : mmf.song_groups)
        {
            if (xsflib::AsciiUpper(entry.song) == name)
            {
                return &entry;
            }
        }

        return nullptr;
    };

    const MmfSongGroup* entry = entry_for(xsflib::AsciiUpper(song));
    if (entry == nullptr)
    {
        entry = entry_for(kDefaultSong);
    }
    if (entry == nullptr)
    {
        throw xsflib::FormatError("Fear.mmf names no song group for the song " + song);
    }

    const std::optional<std::size_t> group = IndexOf(mmf.groups, entry->group);
    if (!group)
    {
        throw xsflib::FormatError("Fear.mmf has no group " + entry->group);
    }

    return static_cast<uint16_t>(*group);
}

// The MIDI set-up of song `id` in the song group `group` of `project`. Throws FormatError, naming the song `name`, if
// the project has no such song group or set-up.
const MidiSetup& SetupOf(const std::vector<Group>& project, uint16_t group, uint16_t id, const std::string& name)
{
    for (const Group& g : project)
    {
        if (g.id != group || g.type != GroupType::kSongs)
        {
            continue;
        }

        for (const MidiSetup& setup : g.midi_setups)
        {
            if (setup.song == id)
            {
                return setup;
            }
        }
    }

    throw xsflib::FormatError("Fear.mmf's project has no MIDI set-up for the song " + name);
}

// The disc's paths of the level scripts, in the order of the levels: first the levels of the game's table at `levels`,
// in its order, then the other files "<name>/<name>.OLC" in the order of their paths in lower case. A level's entry
// has 20 bytes. Its first word is the address of the level's name, and an address of 0 ends the table.
std::vector<std::string> LevelScripts(const AnyCaseFiles& files, const disc::GameFiles& game, uint32_t levels)
{
    constexpr uint32_t kLevelEntry = 20;

    std::vector<std::string> paths;
    std::vector<std::string> lower_paths;
    const auto add = [&](const std::string& lower)
    {
        const std::string* path = files.Find(lower);
        if (path != nullptr && std::find(lower_paths.begin(), lower_paths.end(), lower) == lower_paths.end())
        {
            lower_paths.push_back(lower);
            paths.push_back(*path);
        }
    };

    if (levels != 0)
    {
        const Dol dol = Dol::ParseMain(game.dol);
        for (uint32_t address = levels;; address += kLevelEntry)
        {
            const uint32_t name = dol.Word(address, "the table of levels");
            if (name == 0)
            {
                break;
            }

            const std::string level = xsflib::AsciiLower(dol.Text(name, kLongestText, "a level's name"));
            add(level + "/" + level + ".olc");
        }
    }

    for (const auto& [lower, path] : files.Paths())
    {
        const std::size_t slash = lower.find('/');
        if (slash != std::string::npos && lower.ends_with(".olc") &&
            lower.substr(slash + 1) == lower.substr(0, slash) + ".olc")
        {
            add(lower);
        }
    }

    return paths;
}

// A song of the catalogue: its IDs (two for a pair), and the volumes of the calls that queue them, in the order of the
// levels.
struct GeistSong
{
    std::vector<uint16_t> ids;
    std::vector<uint8_t> volumes;
};

// Adds Geist's songs to `catalogue`, the songs that the scripts queue first (see ReadGeist).
void AddGeistSongs(Catalogue& catalogue, const disc::GameFiles& game, const CatalogueTables& tables,
                   const AnyCaseFiles& files, const Mmf& mmf, const std::vector<Group>& project,
                   const std::vector<PushedGroup>& common)
{
    // Each song's group, set-up and file. A song with the same group, set-up and file as an earlier one joins it.
    std::vector<uint16_t> groups;
    std::vector<const MidiSetup*> setups;
    std::vector<std::vector<uint8_t>> data;
    std::vector<GeistSong> songs;
    std::vector<std::size_t> song_of_id;
    for (std::size_t id = 0; id < mmf.songs.size(); id++)
    {
        const std::string& name = mmf.songs[id];
        const uint16_t group = SongGroupOf(mmf, name);
        const MidiSetup& setup = SetupOf(project, group, static_cast<uint16_t>(id), name);
        std::vector<uint8_t> file = files.Read("Songs/" + name + ".song");
        const auto same = [&](std::size_t other)
        {
            const uint16_t other_id = songs[other].ids.front();
            return groups[other_id] == group && data[other_id] == file && setups[other_id]->channels == setup.channels;
        };

        groups.push_back(group);
        setups.push_back(&setup);
        std::size_t song = 0;
        while (song < songs.size() && !same(song))
        {
            song++;
        }
        if (song == songs.size())
        {
            songs.push_back({});
        }

        songs[song].ids.push_back(static_cast<uint16_t>(id));
        song_of_id.push_back(song);
        data.push_back(std::move(file));
    }

    // The volumes of the calls that queue each song, in the order of the levels. A call without a song of the MMF or
    // without a volume is left out, with a warning for each file.
    std::vector<uint8_t> every_volume;
    for (const std::string& path : LevelScripts(files, game, tables.levels))
    {
        std::size_t left_out = 0;
        std::string places;
        for (const QueueCall& call : ReadQueueCalls(disc::ReadGameFile(game, path), path))
        {
            const std::optional<std::size_t> id = call.song ? IndexOf(mmf.songs, *call.song) : std::nullopt;
            if (id && call.volume)
            {
                songs[song_of_id[*id]].volumes.push_back(*call.volume);
                every_volume.push_back(*call.volume);
            }
            else
            {
                left_out++;
                places += (places.empty() ? "" : ", ") + call.function + " at " + xsflib::Hex(call.offset, 0, true);
            }
        }

        if (left_out != 0)
        {
            catalogue.warnings.push_back(
                path + ": " + std::to_string(left_out) + (left_out == 1 ? " song queue call" : " song queue calls") +
                " left out of the songs' volumes (no song of Fear.mmf, or no known volume): " + places);
        }
    }

    // The songs that the scripts queue, then the others, each in the order of the table of songs.
    std::vector<const GeistSong*> in_order;
    for (const bool queued : {true, false})
    {
        for (const GeistSong& song : songs)
        {
            if (song.volumes.empty() != queued)
            {
                in_order.push_back(&song);
            }
        }
    }

    for (const GeistSong* song : in_order)
    {
        const uint16_t id = song->ids.front();
        Sound sound;
        sound.name = mmf.songs[id];
        sound.id = id;
        sound.song_group = groups[id];
        sound.groups = Joined(common, GroupsStartingWith(mmf, project, xsflib::AsciiUpper(mmf.groups[groups[id]])));
        if (!song->volumes.empty())
        {
            sound.volume = MostCommon(song->volumes);
        }
        else if (!every_volume.empty())
        {
            sound.volume = MostCommon(every_volume);
        }

        AddSong(catalogue, std::move(sound), std::move(data[id]));
    }
}

// Adds Geist's effects to `catalogue`, in the order of their IDs (see ReadGeist).
void AddGeistEffects(Catalogue& catalogue, const AnyCaseFiles& files, const Mmf& mmf,
                     const std::vector<PushedGroup>& common)
{
    constexpr uint32_t kDefault = 0xFF;
    constexpr uint8_t kReverbSend = 0x5B, kPitchWheel = 0x80;
    constexpr int32_t kNoBend = 0x2000;

    const auto in_common = [&common](const ProjectEffect& effect)
    {
        const auto same = [&effect](const PushedGroup& group)
        {
            return group.id == effect.group;
        };
        return std::any_of(common.begin(), common.end(), same);
    };

    // An effect in a common group takes that group. Another takes the first group that lists it.
    std::vector<ProjectEffect> effects = EffectsOf(catalogue.sets[0].project);
    std::stable_partition(effects.begin(), effects.end(), in_common);
    KeepFirstOfEachId(effects);

    const std::vector<EffectSettings> settings = ReadM3d(files.Read("Fear.m3d"));
    for (const ProjectEffect& effect : effects)
    {
        const uint16_t id = effect.row.id;
        Sound sound;
        sound.name = id < mmf.effects.size() ? mmf.effects[id] : EffectName("Fear", id);
        sound.kind = SoundKind::kEffect;
        sound.id = id;
        sound.groups = Joined(common, {{.id = effect.group}});
        if (id < settings.size())
        {
            const EffectSettings& s = settings[id];
            if ((s.volume & 0xFF) != kDefault)
            {
                sound.volume = static_cast<uint8_t>(s.volume);
            }
            if ((s.pan & 0xFF) != kDefault)
            {
                sound.pan = static_cast<uint8_t>(s.pan);
            }
            if (s.reverb != 0)
            {
                sound.controls = {{.controller = kReverbSend, .value = static_cast<int32_t>(s.reverb & 0xFF)},
                                  {.controller = kPitchWheel, .fine = true, .value = kNoBend}};
            }
        }

        catalogue.sounds.push_back(std::move(sound));
    }
}

} // namespace

// Geist's sounds. Fear.mmf holds the pool, the project and the sample directory (CutMmf), and Fear.samp the samples.
// The game's disc library matches paths in any case.
//
// The start-up (0x801719BC) pushes every group whose name starts with "COMMON" (0x80171C4C to 0x80171CB4) and keeps
// them. A song's ID is its index in the MMF's table of songs (0x80171250). The song plays in the group that the table
// of song groups gives it (SongGroupOf). Before it plays, the game pushes the groups whose names start with that
// group's name (0x80171584 to 0x801715D4). The game reads the song from Songs/<name>.song and plays it through
// sndSeqPlayEx on studio 1 (0x80171768). The queue then gives it the call's volume at once (sndSeqVolume at
// 0x80171790). The fade of a call starts only when another song plays. A song therefore pushes the common groups and
// its song group's groups. Two songs with the same file, group and MIDI set-up play the same. The second joins the
// first, under the first's name.
//
// The level scripts queue the songs (ReadQueueCalls). A song plays at the volume that most of its calls give it. Of
// volumes that tie, the call of the earliest level wins: the levels come in the order of the game's table of levels at
// `levels`, then in the order of their paths. The songs that no script queues follow the others, at the volume that
// most of the game's calls give. A call whose song or volume the reader can't follow, or whose song isn't in the MMF's
// table, gets no vote. A warning for each OLC file names those calls.
//
// The effects follow the songs, in the order of their IDs: every effect of the project's effects groups. The game
// starts an effect through 0x8017506C. sndFXStartEx gets the 2D volume and pan of the effect's record in Fear.m3d, on
// studio 2 (0x80175714). A value of 255 leaves MusyX's default: the row of the effect's group. An effect with a reverb
// send other than 0 starts with two parameters instead (0x803263E0 at 0x801756E8): CC91 at the send's low byte, and the
// pitch wheel at its centre. The common groups stay pushed. The scripts push the levels' groups. An effect therefore
// pushes the common groups, then its group where that isn't one of them. An effect that a common group lists takes
// that group. Another takes the first group that lists it. The MMF's table of effects names the effects by ID.
//
// The catalogue has no module: the studios' aux effects are the game's set-up, not the catalogue's.
Catalogue ReadGeist(const disc::GameFiles& game, const CatalogueTables& tables)
{
    const AnyCaseFiles files(game);
    const std::vector<uint8_t> file = files.Read("Fear.mmf");
    const Mmf mmf = CutMmf(file);

    Catalogue catalogue;
    catalogue.sets.push_back({.project = {mmf.project.begin(), mmf.project.end()},
                              .pool = {mmf.pool.begin(), mmf.pool.end()},
                              .sdir = {mmf.sdir.begin(), mmf.sdir.end()},
                              .samples = files.Read("Fear.samp")});
    const std::vector<Group> project = ReadProject(catalogue.sets[0].project);
    const std::vector<PushedGroup> common = GroupsStartingWith(mmf, project, kCommonPrefix);

    AddGeistSongs(catalogue, game, tables, files, mmf, project, common);
    AddGeistEffects(catalogue, files, mmf, common);

    return catalogue;
}

} // namespace ntdlib::musyx::detail
