// SPDX-License-Identifier: MIT

// The DS's converter on the frame (see archive_input.h).

#include "ntdlib/sequence_export/ntr/archive_input.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <regex>
#include <set>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "seqlib/file_name.h"
#include "xsflib/ascii.h"
#include "xsflib/binary.h"

#include "ntdlib/amaze/sound_data.h"
#include "ntdlib/dse/build.h"
#include "ntdlib/dse/driver.h"
#include "ntdlib/dse/files.h"
#include "ntdlib/dse/game_starts.h"
#include "ntdlib/dse/sets.h"
#include "ntdlib/dse/ticks.h"
#include "ntdlib/file_paths.h"
#include "ntdlib/ntr/archive_player.h"
#include "ntdlib/ntr/rom.h"
#include "ntdlib/ntr/snd/driver.h"
#include "ntdlib/sdat/formats.h"
#include "ntdlib/sequence_export/amaze/convert.h"
#include "ntdlib/sequence_export/dse/game_input.h"
#include "ntdlib/sequence_export/frame.h"
#include "ntdlib/sequence_export/krawall/ntr.h"
#include "ntdlib/sequence_export/ntr/convert.h"
#include "ntdlib/sequence_export/ntr/performance.h"
#include "ntdlib/sequence_export/spd/convert.h"
#include "ntdlib/sequence_export/universomo/convert.h"
#include "ntdlib/spd/player.h"
#include "ntdlib/spd/profile.h"

namespace ntdlib::sequence_export::ntr
{

namespace dse = ntdlib::sequence_export::dse;
namespace ums = ntdlib::sequence_export::universomo;
namespace sps = ntdlib::sequence_export::spd;
namespace krs = ntdlib::sequence_export::krawall;
namespace azs = ntdlib::sequence_export::amaze;
namespace fs = std::filesystem;

namespace
{

// Whether the file at `input` starts as a sound archive does, or can't be opened.
bool StartsAsArchive(const fs::path& input)
{
    std::ifstream in(input, std::ios::binary);
    char magic[4] = {};
    if (!in.read(magic, sizeof(magic)))
    {
        return !in.is_open();
    }

    return std::string(magic, sizeof(magic)) == "SDAT";
}

// The output folder of the archive in the image's file at `path`: the file's name without its extension, and the
// archive's number in the file after the first.
std::string FolderName(const std::string& path, std::size_t number)
{
    std::string name = ntdlib::detail::StemOf(path);
    if (number > 0)
    {
        name += "_" + std::to_string(number);
    }

    return seqlib::SafeFileName(name);
}

// The sequences of `input` whose labels or names match `only`.
std::vector<Sequence> Selected(const ArchiveInput& input, const std::regex& only)
{
    std::vector<Sequence> selected;
    for (Sequence& sequence : ArchiveSequences(input))
    {
        if (std::regex_search(sequence.name, only))
        {
            selected.push_back(std::move(sequence));
        }
    }

    return selected;
}

// A folder of the sounds of another driver than the SDK's: its label in the report, its output folder, and the sounds
// that --only picks.
struct FoundGroup
{
    std::string label;
    std::string folder;
    std::vector<Sequence> selected;
};

// Adds to `group` each of `items` whose member `name` matches `only`.
template <typename Item>
void SelectItems(FoundGroup& group, const std::vector<Item>& items, std::string Item::* name, const std::regex& only)
{
    for (std::size_t i = 0; i < items.size(); i++)
    {
        if (std::regex_search(items[i].*name, only))
        {
            group.selected.push_back({i, items[i].*name});
        }
    }
}

// Prints each line of `warnings` as a warning about the input `name`, unless `quiet`.
void PrintWarnings(const std::string& name, const std::vector<std::string>& warnings, bool quiet)
{
    if (quiet)
    {
        return;
    }

    for (const std::string& warning : warnings)
    {
        std::fprintf(stderr, "warning: %s: %s\n", name.c_str(), warning.c_str());
    }
}

// Converts the sounds that `group` selects into its folder in `out_dir`, and returns the count of failures.
template <typename Conversion, typename Convert>
int ConvertGroup(const FoundGroup& group, const fs::path& out_dir, bool quiet, const std::string& samples_folder,
                 const Convert& convert)
{
    if (group.selected.empty())
    {
        return 0;
    }

    const fs::path folder = MakeOutputFolder(out_dir, group.folder, group.label, group.selected.size(), quiet);

    return ConvertAll<Conversion>(group.selected, folder, quiet, samples_folder, convert);
}

// The paragraph of the help on the output folders of an image.
constexpr char kFoldersOfAnImage[] =
    "A cartridge image gives each sound archive in its files a folder of its own in the image's output folder, and so "
    "does each folder of DSE's songs (.smd) and sound effects (.sed). A sound effect is named after its file and its "
    "slot: se_sys_005. The songs of Universomo's driver (.ums, as in Beat City) go in the folder universomo, each "
    "named "
    "after its file: au81. The sounds of Nintendo SPD's driver (sounddata.bin, as in Super Princess Peach) go in the "
    "folder spd, each named after its block and its sound: 01_000. The music files of Krawall on the DS (.mus, as in "
    "M&M's Break 'Em) go in the folder krawall, each named after its file: 1_Menu. The music of Amaze "
    "Entertainment's module player (Sound/SoundData.rom, as in LEGO Star Wars II) goes in the folder amaze, a piece "
    "for each state in which the game starts a music number, named after the number and the state: 10_SECTION1. "
    "Neither gets SFZ files.";

// The help of --dse-model (DseModelOption).
const xsflib::cli::HelpOption kDseModelHelp{
    "--dse-model earlier|later",
    "convert DSE songs and sound effects on the model of Explorers of Time (earlier) or Explorers of Sky (later) where "
    "no model covers the game's driver build; the result only approximates the game. Packs compressed other than with "
    "LZ77 or in GFSA archives aren't found, and give no warning."};

// Reads --dse-model earlier or later into `perform.dse_model`. Returns false for any other option.
bool DseModelOption(const std::string& option, OptionReader& reader, PerformOptions& perform)
{
    if (option != "--dse-model")
    {
        return false;
    }

    const std::string value = reader.Value();
    if (value != "earlier" && value != "later")
    {
        throw std::runtime_error("--dse-model takes earlier or later, not " + value);
    }
    perform.dse_model = value == "earlier" ? ntdlib::dse::Build::kEarlier : ntdlib::dse::Build::kLater;

    return true;
}

} // namespace

std::string UsageText(const ArchiveConverter& archive_converter)
{
    return HelpOf(MakeArchiveConverter(archive_converter));
}

std::vector<ArchiveEntry> ArchiveEntries(const ArchiveInput& input, const ArchiveConverter& archive_converter)
{
    std::vector<ArchiveEntry> entries;
    for (std::size_t i = 0; i < input.sequences.size(); i++)
    {
        entries.push_back({i});
        if (archive_converter.arrangements)
        {
            for (Arrangement& arrangement : archive_converter.arrangements(input, input.sequences[i]))
            {
                entries.push_back({i, std::move(arrangement)});
            }
        }
    }

    return entries;
}

std::vector<Sequence> ArchiveSequences(const ArchiveInput& input)
{
    std::vector<Sequence> sequences;
    for (std::size_t i = 0; i < input.entries.size(); i++)
    {
        const ArchiveEntry& entry = input.entries[i];
        sequences.push_back({i, ntdlib::ntr::Label(input.archive, input.sequences.at(entry.sequence)) +
                                    (entry.arrangement ? entry.arrangement->suffix : "")});
    }

    return sequences;
}

Converter<PerformOptions, ArchiveInput, Conversion> MakeArchiveConverter(const ArchiveConverter& archive_converter)
{
    const ArchiveConverter* c = &archive_converter;
    Converter<PerformOptions, ArchiveInput, Conversion> converter;
    converter.program = c->program;
    converter.version_line = c->version_line;
    // An input is a sound archive or a cartridge image. The usage line keeps the standard's "<input> [<input> ...]", and
    // the error of -o with several inputs takes its word.
    converter.input_word = "input";
    converter.folder_message = "a folder, not a sound archive or a cartridge image";
    converter.samples_folder = seqlib::sfz::kSamplesFolder;
    converter.description = c->description;
    converter.description.push_back(kFoldersOfAnImage);
    converter.seed_help = "the driver's initial random state (default 0x12345678)";
    converter.options = {kVarHelp, kDseModelHelp};
    converter.options.insert(converter.options.end(), c->options.begin(), c->options.end());
    converter.option = [c](const std::string& option, OptionReader& reader, PerformOptions& perform)
    {
        return DseModelOption(option, reader, perform) || (c->option && c->option(option, reader, perform));
    };
    converter.open = [c](const fs::path& input, const std::string&) -> std::optional<ArchiveInput>
    {
        std::optional<std::vector<uint8_t>> bytes = ReadFile(input);
        if (!bytes)
        {
            return std::nullopt;
        }

        ArchiveInput opened;
        opened.bytes = std::make_shared<const std::vector<uint8_t>>(std::move(*bytes));
        opened.archive = sdat::Archive::Parse(*opened.bytes);
        opened.sequences = ntdlib::ntr::Sequences(opened.archive);
        opened.entries = ArchiveEntries(opened, *c);
        return opened;
    };
    converter.sequences = ArchiveSequences;
    converter.prepare =
        [](const fs::path&, const ArchiveInput& input, const Options<PerformOptions>&, PerformOptions& perform)
    {
        perform.build = input.build;
    };
    converter.convert = [c](ArchiveInput& input, std::size_t index, const PerformOptions& perform)
    {
        const ArchiveEntry& entry = input.entries.at(index);
        const ntdlib::ntr::SequenceRef& sequence = input.sequences.at(entry.sequence);
        PerformOptions options = perform;
        std::string label = ntdlib::ntr::Label(input.archive, sequence);
        if (entry.arrangement)
        {
            for (const auto& [variable, value] : entry.arrangement->variables)
            {
                options.variables.try_emplace(variable, value);
            }
            label += entry.arrangement->suffix;
        }
        if (c->game_settings)
        {
            c->game_settings(input, sequence, options);
        }
        if (entry.arrangement)
        {
            const ntdlib::ntr::snd::CommandList& commands = entry.arrangement->commands;
            options.commands.insert(options.commands.end(), commands.begin(), commands.end());
            const std::vector<ntdlib::ntr::TickCommands>& tick_commands = entry.arrangement->tick_commands;
            options.tick_commands.insert(options.tick_commands.end(), tick_commands.begin(), tick_commands.end());
        }
        return ConvertSequence(input.archive, sequence, label, options, c->program);
    };

    return converter;
}

std::optional<int> ConvertImage(const std::string& path, const Options<PerformOptions>& options, const std::regex& only,
                                bool several, std::vector<std::pair<std::filesystem::path, std::string>>& used_folders,
                                const Converter<PerformOptions, ArchiveInput, Conversion>& converter,
                                const ArchiveConverter& archive_converter)
{
    const fs::path input = PathFromUtf8(path);
    std::error_code error;
    if (fs::is_directory(input, error) || StartsAsArchive(input))
    {
        return std::nullopt;
    }

    std::optional<std::vector<uint8_t>> read = ReadFile(input);
    if (!read)
    {
        return std::nullopt;
    }

    const auto bytes = std::make_shared<const std::vector<uint8_t>>(std::move(*read));
    const std::string name = Utf8(input.filename());
    std::optional<ntdlib::ntr::Rom> rom;
    try
    {
        rom = ntdlib::ntr::Rom::Parse(*bytes);
    }
    catch (const xsflib::FormatError& e)
    {
        throw std::runtime_error(std::string("not a sound archive or a DS cartridge image (") + e.what() + ")");
    }

    // The build of the SDK's driver, for the sound archives. An image without one requires none.
    ntdlib::ntr::snd::Build build = ntdlib::ntr::snd::kDefaultBuild;
    bool default_build = false;
    try
    {
        build = ntdlib::ntr::snd::BuildOf(rom->Arm7());
    }
    catch (const std::runtime_error&)
    {
        default_build = true;
    }

    // Each archive in each file, with its folder.
    struct Found
    {
        std::string label; // the image's name and the file's path
        std::string folder;
        ArchiveInput input;
        std::vector<Sequence> selected;
    };
    std::vector<Found> found;
    std::set<std::string> folders = {xsflib::AsciiLower(converter.samples_folder)};
    for (const ntdlib::ntr::RomFile& file : rom->Files())
    {
        std::vector<sdat::Archive> archives = sdat::FindArchives(rom->FileData(file.id));
        const std::string file_path = file.path.empty() ? "file " + std::to_string(file.id) : file.path;
        for (std::size_t i = 0; i < archives.size(); i++)
        {
            Found item{name + "/" + file_path,
                       UniqueFolder(FolderName(file_path, i), folders),
                       {bytes, std::move(archives[i]), build, {}, {}, rom->Header().game_code, file.path, i},
                       {}};
            item.input.sequences = ntdlib::ntr::Sequences(item.input.archive);
            item.input.entries = ArchiveEntries(item.input, archive_converter);
            item.selected = Selected(item.input, only);
            found.push_back(std::move(item));
        }
    }

    if (default_build && !found.empty())
    {
        std::fprintf(stderr,
                     "warning: %s: the ARM7 binary doesn't hold the sound driver's tables; its sequences play "
                     "on the default build\n",
                     name.c_str());
    }

    // DSE's songs and sound effects, loose or in packs, each folder of them with an output folder. They play on the
    // model of the image's build of DSE's driver, or on the model that --dse-model names. Without either, the image's
    // songs and sound effects are left out.
    std::vector<std::vector<uint8_t>> decompressed;
    std::vector<ntdlib::dse::NamedFile> dse_files = ntdlib::dse::FindRomFiles(*rom, decompressed);
    std::optional<ntdlib::dse::Build> dse_build;
    if (!dse_files.empty())
    {
        dse_build = ntdlib::dse::BuildOf(*rom);
        if (!dse_build)
        {
            dse_build = options.perform.dse_model;
        }
        if (!dse_build)
        {
            const std::size_t songs = ntdlib::dse::FindSongSets(dse_files).size();
            const std::size_t effects = ntdlib::dse::FindEffectSets(dse_files).size();
            if (songs + effects > 0)
            {
                std::fprintf(stderr,
                             "warning: %s: DSE's driver is a build that no model covers; %zu songs and %zu banks of "
                             "sound effects aren't converted (--dse-model converts them on another build's model)\n",
                             name.c_str(), songs, effects);
            }
            dse_files.clear();
        }
    }

    // The songs' states, read from the image for a game whose code keeps their levels (ntdlib::dse::GameStarts), once
    // the first song that reads asks for them. An image whose code differs from its game's profile plays its songs at
    // the levels of the rows.
    const std::string game_code = rom->Header().game_code;
    std::optional<ntdlib::dse::GameStarts> game_starts;
    bool starts_read = false;
    const auto tick = [&game_code](const std::string& folder)
    {
        return ntdlib::dse::TickOf(game_code, folder);
    };
    const auto song_states = [&](const std::string& song)
    {
        if (!starts_read)
        {
            starts_read = true;
            try
            {
                game_starts.emplace(*rom);
            }
            catch (const xsflib::FormatError& e)
            {
                std::fprintf(stderr,
                             "warning: %s: the songs' start levels can't be read (%s); they convert at full level\n",
                             name.c_str(), e.what());
            }
        }

        return game_starts ? game_starts->StatesOf(song) : ntdlib::dse::SongStatesOf(game_code, song);
    };

    // The image has a build of DSE's driver wherever it has DSE's files. Without them, the input is empty.
    const dse::GameInput dse_input(name, dse_files,
                                   {.build = dse_build.value_or(ntdlib::dse::Build::kLater),
                                    .tick = tick,
                                    .song_states = song_states,
                                    .held_voices = ntdlib::dse::HeldVoicesOf(game_code),
                                    .voices = ntdlib::dse::VoiceCountOf(game_code)},
                                   only, folders, options.quiet);

    // Universomo's songs, each folder of them with an output folder.
    std::vector<std::string> ums_warnings;
    const std::vector<ums::SongSet> ums_sets = ums::FindSongs(*rom, ums_warnings);
    std::vector<FoundGroup> found_ums;
    for (const ums::SongSet& set : ums_sets)
    {
        FoundGroup group{name + "/" + (set.folder.empty() ? "universomo" : set.folder.substr(0, set.folder.size() - 1)),
                         UniqueFolder("universomo", folders),
                         {}};
        SelectItems(group, set.songs, &ums::SongInput::name, only);
        found_ums.push_back(std::move(group));
    }
    PrintWarnings(name, ums_warnings, options.quiet);

    // Nintendo SPD's sounds, with an output folder for the sound data. A file is a song with the branch flag that it
    // plays with: 0, or a variant of the game's profile. A song that only starts another song, and a section that only
    // a variant reaches, get no file. The log names them.
    struct SpdFile
    {
        std::size_t song = 0;
        int branch_flag = 0;
        std::string name;
    };
    std::vector<std::string> spd_warnings;
    const std::vector<sps::SongSet> spd_sets = sps::FindSongs(*rom, spd_warnings);
    const ntdlib::spd::Profile spd_profile = ntdlib::spd::ProfileOf(rom->Header().game_code);
    std::vector<FoundGroup> found_spd;
    std::vector<std::vector<SpdFile>> spd_files;
    std::vector<std::vector<std::string>> spd_notes;
    for (const sps::SongSet& set : spd_sets)
    {
        FoundGroup group{name + "/" + set.info.path, UniqueFolder("spd", folders), {}};
        std::vector<SpdFile> files;
        std::vector<std::string> notes;
        for (std::size_t i = 0; i < set.info.songs.size(); i++)
        {
            const std::string song = ntdlib::spd::SongName(set.info, static_cast<int>(i));
            const bool selected = std::regex_search(song, only);
            if (const auto section = ntdlib::spd::SectionOf(spd_profile, song))
            {
                if (selected)
                {
                    notes.push_back(song + ": section of " + std::string(section->piece) + " (branch flag 1)");
                }
                continue;
            }
            if (const std::optional<int> target =
                    ntdlib::spd::RedirectOf(set.data, set.blocks, set.info, static_cast<int>(i)))
            {
                if (selected)
                {
                    notes.push_back(song + ": alias of " + ntdlib::spd::SongName(set.info, *target));
                }
                continue;
            }

            if (selected)
            {
                group.selected.push_back({files.size(), song});
                files.push_back({i, 0, song});
            }
            for (const ntdlib::spd::Variant& variant : spd_profile.variants)
            {
                const std::string variant_name = song + std::string(variant.suffix);
                if (variant.sound == song && std::regex_search(variant_name, only))
                {
                    group.selected.push_back({files.size(), variant_name});
                    files.push_back({i, variant.branch_flag, variant_name});
                }
            }
        }
        found_spd.push_back(std::move(group));
        spd_files.push_back(std::move(files));
        spd_notes.push_back(std::move(notes));
    }
    PrintWarnings(name, spd_warnings, options.quiet);

    // Krawall's music files, with an output folder. Each is named after its file.
    std::vector<std::string> krawall_warnings;
    const std::optional<krs::NtrPieces> krawall = krs::FindNtrPieces(*rom, krawall_warnings);
    std::vector<FoundGroup> found_krawall;
    if (krawall && !krawall->files.empty())
    {
        FoundGroup group{
            name + "/" + ntdlib::detail::FolderOf(krawall->files.front().path), UniqueFolder("krawall", folders), {}};
        if (group.label.ends_with('/'))
        {
            group.label.pop_back();
        }

        SelectItems(group, krawall->files, &ntdlib::krawall::NtrMusicFile::name, only);
        found_krawall.push_back(std::move(group));
    }
    PrintWarnings(name, krawall_warnings, options.quiet);

    // The pieces of Amaze Entertainment's module player, with an output folder. Each is named after its number and its
    // state.
    std::vector<std::string> amaze_warnings;
    const std::optional<azs::Pieces> amaze = azs::FindPieces(*rom, amaze_warnings);
    std::vector<FoundGroup> found_amaze;
    if (amaze && !amaze->pieces.empty())
    {
        FoundGroup group{name + "/" + ntdlib::amaze::kSoundDataPath, UniqueFolder("amaze", folders), {}};
        SelectItems(group, amaze->pieces, &azs::Piece::name, only);
        found_amaze.push_back(std::move(group));
    }
    PrintWarnings(name, amaze_warnings, options.quiet);

    if (options.list)
    {
        if (several)
        {
            std::printf("%s:\n", name.c_str());
        }
        for (const Found& item : found)
        {
            ListFolder(item.label, item.selected, several);
        }
        dse_input.List(several);
        for (const std::vector<FoundGroup>* list : {&found_ums, &found_spd, &found_krawall, &found_amaze})
        {
            for (const FoundGroup& group : *list)
            {
                ListFolder(group.label, group.selected, several);
            }
        }
        return 0;
    }

    const auto selects = [](const auto& item)
    {
        return !item.selected.empty();
    };
    const auto any_group_selects = [&](const std::vector<FoundGroup>* groups)
    {
        return std::ranges::any_of(*groups, selects);
    };
    const std::array<const std::vector<FoundGroup>*, 4> groups = {&found_ums, &found_spd, &found_krawall, &found_amaze};
    if (std::ranges::none_of(found, selects) && !dse_input.Selects() && std::ranges::none_of(groups, any_group_selects))
    {
        std::fprintf(stderr, "error: %s: no sequences%s\n", name.c_str(), options.only.empty() ? "" : " match");
        return 1;
    }

    const fs::path out_dir =
        options.output.empty()
            ? input.parent_path() / PathFromUtf8(seqlib::SafeFileName(Utf8(input.stem()) + "_" + converter.program))
            : PathFromUtf8(options.output);
    CheckOutputFolder(out_dir, used_folders);
    fs::create_directories(out_dir);
    used_folders.emplace_back(out_dir, name);

    int failed = 0;
    for (Found& item : found)
    {
        if (item.selected.empty())
        {
            continue;
        }

        const fs::path folder = MakeOutputFolder(out_dir, item.folder, item.label, item.selected.size(), options.quiet);

        PerformOptions perform = options.perform;
        perform.build = build;
        const auto convert = [&](std::size_t index)
        {
            return converter.convert(item.input, index, perform);
        };
        failed += ConvertAll<Conversion>(item.selected, folder, options.quiet, converter.samples_folder, convert);
    }

    failed += dse_input.Convert(out_dir, options.perform.loops, converter.program, converter.samples_folder,
                                options.perform.known_bugs);

    for (std::size_t g = 0; g < found_ums.size(); g++)
    {
        const ums::SongSet& set = ums_sets[g];
        const auto convert = [&](std::size_t index)
        {
            const ums::SongInput& song = set.songs.at(index);
            const ums::PerformOptions perform{.loops = options.perform.loops, .loop = song.loop};
            return ums::ConvertSequence(song.song, set.bank, song.name, perform, converter.program);
        };
        failed +=
            ConvertGroup<ums::Conversion>(found_ums[g], out_dir, options.quiet, converter.samples_folder, convert);
    }

    for (std::size_t g = 0; g < found_spd.size(); g++)
    {
        const FoundGroup& group = found_spd[g];
        if (group.selected.empty())
        {
            continue;
        }

        const fs::path folder =
            MakeOutputFolder(out_dir, group.folder, group.label, group.selected.size(), options.quiet);
        if (!options.quiet)
        {
            for (const std::string& note : spd_notes[g])
            {
                std::printf("  %s\n", note.c_str());
            }
        }

        const sps::SongSet& set = spd_sets[g];
        const std::vector<SpdFile>& files = spd_files[g];
        const auto convert = [&](std::size_t index)
        {
            const SpdFile& file = files.at(index);
            const ntdlib::spd::SongEntry& entry = set.info.songs.at(file.song);
            const int slot = set.info.blocks.at(static_cast<std::size_t>(entry.block)).slot;
            const sps::PerformOptions perform{.loops = options.perform.loops, .branch_flag = file.branch_flag};
            try
            {
                return sps::ConvertSequence(sps::SoundDataOf(set, static_cast<int>(file.song)), slot, entry.sound + 1,
                                            file.name, perform, converter.program);
            }
            catch (const ntdlib::spd::NoSetB&)
            {
                // A sound of set A that plays the instruments of a scene's set B. The image doesn't say which scene's.
                throw NotConverted("plays the instruments of a scene, and the image doesn't say which scene");
            }
        };
        failed += ConvertAll<sps::Conversion>(group.selected, folder, options.quiet, converter.samples_folder, convert);
    }

    const auto convert_krawall = [&](std::size_t index)
    {
        return krs::ConvertNtrPiece(*rom, *krawall, index, options.perform.loops, converter.program);
    };
    for (const FoundGroup& group : found_krawall)
    {
        failed +=
            ConvertGroup<krs::NtrConversion>(group, out_dir, options.quiet, converter.samples_folder, convert_krawall);
    }

    const auto convert_amaze = [&](std::size_t index)
    {
        return azs::ConvertPiece(*rom, *amaze, index, options.perform.loops, converter.program);
    };
    for (const FoundGroup& group : found_amaze)
    {
        failed += ConvertGroup<azs::Conversion>(group, out_dir, options.quiet, converter.samples_folder, convert_amaze);
    }

    return failed > 0 ? 1 : 0;
}

int RunArchiveConverter(int argc, char** argv, const ArchiveConverter& archive_converter)
{
    const auto run = [&archive_converter](const std::vector<std::string>& args)
    {
        return RunArchiveConverter(args, archive_converter);
    };

    return RunMain(argc, argv, run);
}

int RunArchiveConverter(const std::vector<std::string>& args, const ArchiveConverter& archive_converter)
{
    const Converter<PerformOptions, ArchiveInput, Conversion> converter = MakeArchiveConverter(archive_converter);
    const OtherInput<PerformOptions> image =
        [&converter, &archive_converter](const std::string& path, const Options<PerformOptions>& options,
                                         const std::regex& only, bool several,
                                         std::vector<std::pair<fs::path, std::string>>& used)
    {
        return ConvertImage(path, options, only, several, used, converter, archive_converter);
    };

    return Run(args, converter, image);
}

} // namespace ntdlib::sequence_export::ntr
