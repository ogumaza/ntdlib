// SPDX-License-Identifier: MIT

// DSE's songs and sound effects in a game's files as the frame converts them (frame.h): each folder of them with an
// output folder, the tick of each folder, and the states in which the game starts each song. A converter of a
// console's games finds the files and reads from the game's code what it gives them (GameValues). GameInput does the
// rest.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <regex>
#include <set>
#include <span>
#include <string>
#include <vector>

#include "xsflib/known_bugs.h"

#include "ntdlib/dse/driver.h"
#include "ntdlib/dse/game_starts.h"
#include "ntdlib/dse/sets.h"
#include "ntdlib/dse/ticks.h"
#include "ntdlib/rvl/snd/ssd_setups.h"
#include "ntdlib/sequence_export/dse/sequence_input.h"
#include "ntdlib/sequence_export/frame.h"

namespace ntdlib::sequence_export::dse
{

// What a game's code gives its DSE files.
struct GameValues
{
    // The build of the game's DSE driver.
    ntdlib::dse::Build build = ntdlib::dse::Build::kLater;

    // The tick of the files in `folder`, a folder of SequenceInput, as ntdlib::dse::TickOf gives it.
    std::function<ntdlib::dse::GameTick(const std::string& folder)> tick;

    // The states in which the game starts the song at `path`, a path of the game's files, as
    // ntdlib::dse::SongStatesOf gives them. Each state gets a file.
    std::function<std::vector<ntdlib::dse::SongState>(const std::string& path)> song_states;

    // The voices that the game holds from its start-up on (ntdlib::dse::HeldVoicesOf).
    uint16_t held_voices = 0;

    // The count of the voices that the game's settings give its DS driver (ntdlib::dse::VoiceCountOf). A title on the
    // revolution build takes the count of its setup.
    int voices = ntdlib::dse::Driver::kVoices;

    // For a title on the revolution build: the SHA-1 of its main program in lowercase hex. The SHA-1 finds the setup
    // that gives SSD the levels of its buses, its voices and the start of a song (rvl::snd::SsdSetupOf,
    // PerformOptions::bus_levels, voices and song_start). A title without a known setup converts without its sends,
    // with a warning.
    std::string main_program_sha1;
};

// DSE's songs and sound effects of a game, read, in their folders. Each folder of the game's files that contains them
// gets an output folder. A folder whose tick GameValues::tick gives as unknown for a listed game is left out, with a
// warning. A game that the ticks don't list plays with the driver's default tick (Driver::kTickMicroseconds), with a
// warning. A title on the revolution build plays with SSD's tick (Driver::kRevolutionTickMicroseconds). Every known
// title takes that tick. Each of its songs plays every wave bank of its folder (ntdlib::dse::FindSequenceSet).
class GameInput
{
public:
    // Reads the songs and sound effects of `files`. The files must outlive the input. `name` names the input in the
    // labels of its folders and in its warnings. The folders take names that `folders` doesn't contain yet
    // (UniqueFolder), and `only` selects the files to convert by their names. Prints the warnings of the files that are
    // left out. The other warnings are printed unless `quiet`.
    GameInput(const std::string& name, std::span<const ntdlib::dse::NamedFile> files, GameValues values,
              const std::regex& only, std::set<std::string>& folders, bool quiet);

    // Whether `only` selects any file.
    bool Selects() const;

    // The names of the output folders that Convert writes in its `out_dir`: those of the folders with a selected file,
    // in order.
    std::vector<std::string> SelectedFolders() const;

    // On the revolution build, the title's setup that GameValues::main_program_sha1 selects (rvl::snd::SsdSetupOf).
    // Nothing for a title without a known setup and on the DS's builds.
    const ntdlib::rvl::snd::SsdSetup* Setup() const;

    // Prints the folders and their selected files for --list. With `several` inputs, the lines are indented under the
    // input's name (ListFolder).
    void List(bool several) const;

    // Converts the selected files as `program`, with `loops` passes of each loop, each folder into its output folder in
    // `out_dir`. The folders' SFZ files share the samples folder `samples_folder` (ConvertAll). `known_bugs` says how
    // the driver plays its known bugs (PerformOptions::known_bugs). A program with --fix-driver-bugs passes its
    // setting: the default keeps the call of 10.0 valid. Returns the number of files that failed.
    int Convert(const std::filesystem::path& out_dir, int loops, const std::string& program,
                const std::string& samples_folder,
                xsflib::KnownBugSetting known_bugs = xsflib::KnownBugSetting::kFollowMode) const;

private:
    // A file of a folder's conversion: a song or a sound effect in one of its states.
    struct File
    {
        std::size_t input = 0; // an index into the folder's `inputs`
        ntdlib::dse::SongState state;
    };

    // A folder of the game's files, with its output folder.
    struct Folder
    {
        std::string label;
        std::string folder;
        std::vector<std::size_t> inputs; // indices into `inputs_`
        std::vector<File> files;
        std::vector<Sequence> selected; // indices into `files`
        int tick_microseconds = 0;
    };

    GameValues values_;
    const ntdlib::rvl::snd::SsdSetup* setup_ = nullptr;
    std::array<uint8_t, 2> bus_levels_ = {}; // PerformOptions::bus_levels
    int voices_ = ntdlib::dse::Driver::kRevolutionVoices; // PerformOptions::voices
    // A revolution title's start of a song (rvl::snd::SsdSongStart), in place of the start of each file's state.
    std::optional<ntdlib::dse::StartParameters> song_start_;
    bool quiet_ = false;
    std::vector<SequenceInput> inputs_;
    std::vector<Folder> folders_;
};

} // namespace ntdlib::sequence_export::dse
