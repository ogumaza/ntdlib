// SPDX-License-Identifier: MIT

// DSE's songs and sound effects of a game as the frame converts them (see game_input.h).

#include "ntdlib/sequence_export/dse/game_input.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "seqlib/file_name.h"
#include "xsflib/files.h"

#include "ntdlib/dse/driver.h"
#include "ntdlib/dse/game_starts.h"
#include "ntdlib/dse/sets.h"
#include "ntdlib/dse/ticks.h"
#include "ntdlib/file_paths.h"
#include "ntdlib/rvl/snd/ssd_setups.h"
#include "ntdlib/sequence_export/dse/convert.h"
#include "ntdlib/sequence_export/dse/sequence_input.h"
#include "ntdlib/sequence_export/frame.h"

namespace ntdlib::sequence_export::dse
{

namespace fs = std::filesystem;

namespace
{

// The levels of the buses that `setup` gives SSD.
std::array<uint8_t, 2> BusLevelsOf(const ntdlib::rvl::snd::SsdSetup& setup)
{
    std::array<uint8_t, 2> levels = {};
    for (const ntdlib::rvl::snd::SsdCall& call : setup.calls)
    {
        if (call.kind == ntdlib::rvl::snd::SsdCallKind::kSoundEffect && call.args[0] < levels.size())
        {
            levels[call.args[0]] = static_cast<uint8_t>(std::min<uint32_t>(call.args[2], 127));
        }
    }

    return levels;
}

} // namespace

GameInput::GameInput(const std::string& name, std::span<const ntdlib::dse::NamedFile> files, GameValues values,
                     const std::regex& only, std::set<std::string>& folders, bool quiet)
    : values_(std::move(values)), quiet_(quiet)
{
    std::vector<std::string> warnings;
    inputs_ = ReadSequences(files, warnings);

    // A title on the revolution build plays with SSD's tick, and with the levels of the buses, the voices and the start
    // of a song of its setup.
    const bool revolution = values_.build == ntdlib::dse::Build::kRevolution;
    const int default_tick_microseconds =
        revolution ? ntdlib::dse::Driver::kRevolutionTickMicroseconds : ntdlib::dse::Driver::kTickMicroseconds;
    if (!revolution)
    {
        voices_ = values_.voices;
    }
    else
    {
        setup_ = ntdlib::rvl::snd::SsdSetupOf(values_.main_program_sha1);
        if (setup_ != nullptr)
        {
            bus_levels_ = BusLevelsOf(*setup_);
            voices_ = ntdlib::rvl::snd::SsdVoiceCount(*setup_);
            song_start_ = ntdlib::rvl::snd::SsdSongStart(*setup_);
        }
        else if (!inputs_.empty())
        {
            warnings.push_back(
                "the setup of the title's sound driver is unknown: the songs convert with 64 voices, their default "
                "start and no effect sends");
        }
    }

    // Each folder plays with the tick that the game's settings give it. Files of a folder whose tick is unknown are
    // counted for the warning.
    struct UnknownTick
    {
        std::size_t songs = 0;
        std::size_t effects = 0;
    };
    std::map<std::string, UnknownTick> unknown_ticks;
    bool default_tick = false;
    for (std::size_t i = 0; i < inputs_.size(); i++)
    {
        const SequenceInput& input = inputs_[i];
        const ntdlib::dse::GameTick tick = values_.tick ? values_.tick(input.folder) : ntdlib::dse::GameTick{};
        if (tick.listed && !tick.tick_microseconds)
        {
            UnknownTick& unknown = unknown_ticks[input.folder];
            (input.effects ? unknown.effects : unknown.songs)++;
            continue;
        }
        default_tick = default_tick || (!tick.listed && !revolution);

        if (folders_.empty() || input.folder != inputs_[folders_.back().inputs[0]].folder)
        {
            const std::string dse_path = input.folder.empty() ? "dse" : input.folder.substr(0, input.folder.size() - 1);
            const std::string base = seqlib::SafeFileName(xsflib::FileNameOf(dse_path));
            folders_.push_back({.label = name + "/" + dse_path,
                                .folder = UniqueFolder(base, folders),
                                .tick_microseconds = tick.tick_microseconds.value_or(default_tick_microseconds)});
        }

        // A song that the game starts in several states gets a file for each, after the first with the state's suffix.
        // --only selects a state by its file's name.
        Folder& folder = folders_.back();
        const std::vector<ntdlib::dse::SongState> states = input.effects || !values_.song_states
                                                               ? std::vector<ntdlib::dse::SongState>(1)
                                                               : values_.song_states(input.ref.path);
        for (const ntdlib::dse::SongState& state : states)
        {
            const std::string file_name = input.name + state.suffix;
            if (std::regex_search(file_name, only))
            {
                folder.selected.push_back({folder.files.size(), file_name});
            }
            folder.files.push_back({folder.inputs.size(), state});
        }
        folder.inputs.push_back(i);
    }

    for (const auto& [folder, unknown] : unknown_ticks)
    {
        std::fprintf(stderr,
                     "warning: %s: %s: the DSE driver's tick is unknown for this folder; %zu songs and %zu sound "
                     "effects aren't converted\n",
                     name.c_str(), folder.c_str(), unknown.songs, unknown.effects);
    }
    if (!quiet_)
    {
        if (default_tick)
        {
            std::fprintf(stderr,
                         "warning: %s: the DSE driver's tick is unknown for this game; its songs convert with the "
                         "default of 10 ms, and note timing may be off by a few hundredths of a second\n",
                         name.c_str());
        }
        for (const std::string& warning : warnings)
        {
            std::fprintf(stderr, "warning: %s: %s\n", name.c_str(), warning.c_str());
        }
    }
}

bool GameInput::Selects() const
{
    return std::ranges::any_of(folders_, [](const Folder& folder) { return !folder.selected.empty(); });
}

std::vector<std::string> GameInput::SelectedFolders() const
{
    std::vector<std::string> names;
    for (const Folder& folder : folders_)
    {
        if (!folder.selected.empty())
        {
            names.push_back(folder.folder);
        }
    }

    return names;
}

const ntdlib::rvl::snd::SsdSetup* GameInput::Setup() const
{
    return setup_;
}

void GameInput::List(bool several) const
{
    for (const Folder& folder : folders_)
    {
        ListFolder(folder.label, folder.selected, several);
    }
}

int GameInput::Convert(const fs::path& out_dir, int loops, const std::string& program,
                       const std::string& samples_folder, xsflib::KnownBugSetting known_bugs) const
{
    int failed = 0;
    for (const Folder& folder : folders_)
    {
        if (folder.selected.empty())
        {
            continue;
        }

        const fs::path path = MakeOutputFolder(out_dir, folder.folder, folder.label, folder.selected.size(), quiet_);

        // The folder's sequences share its samples. Two banks of one id get distinct names for their waves.
        std::vector<const SequenceInput*> sequences;
        for (const std::size_t i : folder.inputs)
        {
            sequences.push_back(&inputs_[i]);
        }
        const std::vector<std::map<uint16_t, std::string>> sfz_names = SfzBankNames(sequences);

        const auto convert = [&](std::size_t index)
        {
            const File& file = folder.files.at(index);
            const SequenceInput& sequence = *sequences.at(file.input);
            const PerformOptions perform{.loops = loops,
                                         .build = values_.build,
                                         .tick_microseconds = folder.tick_microseconds,
                                         .song_start = song_start_.value_or(ntdlib::dse::StartOf(file.state)),
                                         .held_voices = values_.held_voices,
                                         .bus_levels = bus_levels_,
                                         .voices = voices_,
                                         .known_bugs = known_bugs};
            return ConvertSequence(sequence.Files(), sequence.name + file.state.suffix, perform, program,
                                   sfz_names.at(file.input));
        };
        failed += ConvertAll<Conversion>(folder.selected, path, quiet_, samples_folder, convert);
    }

    return failed;
}

} // namespace ntdlib::sequence_export::dse
