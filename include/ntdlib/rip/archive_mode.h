// SPDX-License-Identifier: MIT

// A PSF rip tool's archive mode for NintendoWare's FSAR sound archives on the Wii U and the Switch, on xsflib's rip
// frame (xsflib/cli/rip.h): it rips a game's sound archives, or a loose one, into a library and a mini per sequence. A
// tool gives its format's names, the archive reader's options and its length analysis in an ArchiveRipTool. A tool
// whose game mode runs the game's code also gives the hooks for that mode. The header requires xsflib::cli.

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <regex>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "xsflib/cli/length_analysis.h"
#include "xsflib/cli/rip.h"
#include "xsflib/files.h"
#include "xsflib/psf/psf.h"
#include "xsflib/rip/file_names.h"
#include "xsflib/rip/length_tags.h"
#include "xsflib/rip/tool.h"
#include "xsflib/text.h"

#include "ntdlib/rip/archive.h"
#include "ntdlib/rip/skip.h"
#include "ntdlib/sar/formats.h"
#include "ntdlib/shortest_decimal.h"

namespace ntdlib::rip
{

// What differs between the rip formats' archive modes. `Format` is the rip format's types (BuildArchiveLibrary). `Rip`
// holds what a sound archive is ripped with: at least its file `archive` and the group files `groups`, as
// Format::FileChunk, and the descriptor's `settings`, as Format::ArchiveDescriptor. The length analysis plays with the
// same settings.
template <typename Format, typename Rip>
struct ArchiveRipTool
{
    using FileChunk = typename Format::FileChunk;
    using Settings = typename Format::ArchiveDescriptor;

    // The format's name in its tags (`<format>by` and `<format>_mode`, xsflib::cli::RipTags) and in the names of sounds
    // without a label (`<format>_sound`), and the minis' name in the messages, such as "minipsf".
    std::string format;
    std::string mini_word;

    // The extensions of the format's libraries and minis, such as ".psflib" and ".minipsf".
    std::string library_extension;
    std::string mini_extension;

    // The archive reader's options for the format's archives.
    sar::Options sar_options;

    // Works out the timings of `jobs` by playing them with `settings` on the format's model, on `threads` threads. A
    // job's volume scales what the analysis counts as sound. The player scales the output by the mini's volume tag. The
    // minis' length tags count from the first sample that isn't 0 (xsflib::rip::LengthFrom::kFirstSound). A timing
    // that sounds requires `first_sample_ms`: the rip stops at a mini without one.
    std::function<void(std::vector<Job>& jobs, sar::SoundArchive archive, const Settings& settings, unsigned threads)>
        analyze_lengths;

    // Whether a rip plays with the group files kept outside the archive. A game mode that runs the game's code loads
    // none.
    std::function<bool(const Rip&)> uses_groups = [](const Rip&)
    {
        return true;
    };

    // The mode in the tags (xsflib::cli::RipTags), or null for none.
    std::function<const char*(const Rip&)> mode = [](const Rip&) -> const char*
    {
        return nullptr;
    };

    // Whether a rip's library holds only the files that its sequences play, and the group files that hold them
    // (KeepSequenceData). An archive mode's model reads nothing else. A game mode that runs the game's code reads each
    // file at the place that the archive's file table gives. Its library keeps the archive's layout. Its build_library
    // can put zeros in place of the files that the sequences don't play (KeepLoadedFiles). By default, every library
    // holds the whole archive.
    std::function<bool(const Rip&)> keeps_sequence_data = [](const Rip&)
    {
        return false;
    };

    // The sounds of `archive`, the rip's archive, that the jobs play without being jobs themselves, such as a sound
    // that a job's script starts. A library that holds only the files that its sequences play (keeps_sequence_data)
    // keeps theirs too. Null for none.
    std::function<std::vector<uint32_t>(const Rip&, const sar::SoundArchive& archive, const std::vector<Job>& jobs)>
        played_sounds;

    // The factor that the game's code gives a sound, outside the sound archive. The sound's mini holds it as its volume
    // tag. Null for none.
    std::function<float(const Rip&, const Job&)> sound_volume;

    // The variants of a sound that waits for variables that the game sets when it starts the sound, such as the
    // material of the ground under a footstep. Each variant gives the variables that it plays with, by their numbers in
    // the format's tag (variables_tag). A sound with variants is ripped once for each of them, and not without them.
    // A variant's label is the sound's label, a space and its variables as format_variables writes them, such as
    // "SE_STEP 15=1". Its mini holds the variables in variables_tag. The length analysis gets them in Job::variables.
    // By default no sound has variants.
    std::function<std::vector<xsflib::psf::Variables>(const Rip&, const Job&)> variants = [](const Rip&, const Job&)
    {
        return std::vector<xsflib::psf::Variables>();
    };

    // The tag that holds a variant's variables in its mini, such as "csf_var". A format whose tool gives variants
    // requires it. A format that holds a job's variables in the mini's reserved area (mini_reserved) leaves it empty.
    // Its minis then get no tag for them.
    std::string variables_tag;

    // The text of a variant's variables in its label and in variables_tag. By default, the form of the PSF tag
    // 3sf_var (xsflib::psf::FormatVariables).
    std::function<std::string(const xsflib::psf::Variables&)> format_variables = xsflib::psf::FormatVariables;

    // The tags that hold a job's tempo ratio and pitch (Job::tempo_ratio and Job::pitch) in its mini, such as
    // "csf_tempo" and "csf_pitch". A mini gets a tag only when its value isn't 1. Empty for no tag.
    std::string tempo_tag;
    std::string pitch_tag;

    // Whether the tag `<format>_sound` of a later state or a variant holds the sound's label alone. Otherwise the tag
    // holds the job's label, as the title does: the sound's label with the state's or the variant's name.
    bool sound_tag_holds_sound_label = false;

    // The library of a rip that plays the sequences at `sounds`, by their indices in the archive, with `tags`. By
    // default it's an archive-mode library (BuildArchiveLibrary). The default doesn't use `sounds`.
    std::function<std::vector<uint8_t>(const Rip&, std::span<const uint32_t> sounds, const xsflib::psf::Tags& tags)>
        build_library = [](const Rip& to_rip, std::span<const uint32_t>, const xsflib::psf::Tags& tags)
    {
        return BuildArchiveLibrary<Format>(to_rip.archive, to_rip.groups, to_rip.settings, tags);
    };

    // The states that a rip plays the selected sounds in, where the game's code sets the volumes of their tracks: the
    // jobs that take the place of `selected`, each with the track volumes of one state. Each sound comes in the state
    // that the game starts it in, under its label, followed by its later states, each under a label that names the
    // state. --only then picks the jobs by their labels. By default, `selected` as it is.
    std::function<std::vector<Job>(const Rip&, const std::vector<Job>& selected)> sound_states =
        [](const Rip&, const std::vector<Job>& selected)
    {
        return selected;
    };

    // The reserved area of a job's mini: a descriptor that takes the place of the library's, or nothing. A job whose
    // tracks aren't all at 1 has to have one. By default nothing.
    std::function<std::vector<uint8_t>(const Rip&, const Job& job)> mini_reserved = [](const Rip&, const Job&)
    {
        return std::vector<uint8_t>{};
    };
};

// Sets tag `name` to `value` as the shortest decimal that reads back as the same float. A value of 1 and an empty name
// set nothing.
inline void SetRatioTag(const std::string& name, float value, xsflib::psf::Tags& tags)
{
    if (value == 1.0f || name.empty())
    {
        return;
    }

    tags[name] = ShortestDecimal(value);
}

// The jobs that rip `selected` in the states that `tool` gives them (ArchiveRipTool::sound_states), in order. A job is
// left out when its label doesn't match `only`. --only can therefore pick a later state alone, or a sound without its
// later states.
template <typename Format, typename Rip>
std::vector<Job> WithSoundStates(const ArchiveRipTool<Format, Rip>& tool, const Rip& to_rip,
                                 const std::vector<Job>& selected, const std::regex& only)
{
    std::vector<Job> jobs = tool.sound_states(to_rip, selected);
    std::erase_if(jobs, [&only](const Job& job) { return !std::regex_search(job.label, only); });

    return jobs;
}

// Adds `to_rip`'s group files to `archive` when the rip plays with them.
template <typename Format, typename Rip>
void AddGroupFiles(const ArchiveRipTool<Format, Rip>& tool, const Rip& to_rip, sar::SoundArchive& archive)
{
    if (tool.uses_groups(to_rip))
    {
        for (const auto& group : to_rip.groups)
        {
            archive.AddGroupFile(group.data);
        }
    }
}

// `jobs`, with each job whose sound has variants (ArchiveRipTool::variants) replaced by a job for each variant, in the
// order that the variants come.
template <typename Format, typename Rip>
std::vector<Job> AddVariants(const ArchiveRipTool<Format, Rip>& tool, const Rip& to_rip, std::vector<Job> jobs)
{
    std::vector<Job> ripped;
    for (Job& job : jobs)
    {
        const std::vector<xsflib::psf::Variables> variants = tool.variants(to_rip, job);
        if (variants.empty())
        {
            ripped.push_back(std::move(job));
            continue;
        }

        for (const xsflib::psf::Variables& variables : variants)
        {
            Job variant = job;
            variant.label += " " + tool.format_variables(variables);
            variant.variables = variables;
            ripped.push_back(std::move(variant));
        }
    }

    return ripped;
}

// Cuts `to_rip`'s archive down to the files that `jobs` and `more_sounds` play, and its group files down to those that
// hold any of them (KeepSequenceData). `archive` is `to_rip`'s archive, with the group files that the rip plays with.
// Leaves both whole, after a warning, when those files can't be cut out of the archive.
template <typename Format, typename Rip>
void KeepJobsData(const sar::SoundArchive& archive, const std::vector<Job>& jobs, std::span<const uint32_t> more_sounds,
                  Rip& to_rip)
{
    std::vector<uint32_t> sounds;
    for (const Job& job : jobs)
    {
        sounds.push_back(job.index);
    }
    sounds.insert(sounds.end(), more_sounds.begin(), more_sounds.end());

    std::optional<LibraryFiles<typename Format::FileChunk>> kept =
        KeepLibraryFiles(archive, to_rip.archive.path, to_rip.groups, sounds, {}, false);
    if (kept)
    {
        to_rip.archive.data = std::move(kept->archive);
        to_rip.groups = std::move(kept->groups);
    }
}

// What RipArchive did: the number of minis that it wrote, or -1 after an error, and the text of the sounds that it
// skipped (xsflib::cli::SkippedText). `picked` is false when --only or --bgm picked no sound of the archive: a rip of
// a game then prints no line for it.
struct RippedArchive
{
    int minis = 0;
    std::string skipped;
    bool picked = true;
};

// Rips one sound archive into `out_dir`, and adds the number of jobs that --only and --bgm picked to `matched`.
// `names` is the registry of file names for `out_dir`. The caller prints the last line of the rip.
template <typename Format, typename Rip>
RippedArchive RipArchive(const ArchiveRipTool<Format, Rip>& tool, const std::filesystem::path& out_dir,
                         xsflib::rip::FileNames& names, const std::string& lib_base, Rip to_rip,
                         const std::string& game_name, const xsflib::cli::RipOptions& o, std::size_t& matched)
{
    const std::string& path = to_rip.archive.path;
    std::optional<sar::SoundArchive> archive = LoadArchiveToRip(to_rip.archive.data, path, tool.sar_options);
    if (!archive)
    {
        return {-1, ""};
    }

    AddGroupFiles(tool, to_rip, *archive);

    // --only picks from the sounds' states (WithSoundStates), whose labels can differ from the sounds'.
    const std::vector<Job> selected = SelectSounds(*archive, std::regex(""), o.bgm);
    std::map<uint32_t, std::string> sound_labels;
    for (const Job& job : selected)
    {
        sound_labels.emplace(job.index, job.label);
    }
    std::vector<Job> jobs = WithSoundStates(tool, to_rip, selected, o.only);
    matched += jobs.size();
    if (jobs.empty())
    {
        // An archive without sequences has nothing to rip. One in which --only or --bgm picked nothing isn't reported.
        return {.picked = o.only_text.empty() && !o.bgm};
    }

    if (tool.sound_volume)
    {
        for (Job& job : jobs)
        {
            job.volume = tool.sound_volume(to_rip, job);
        }
    }

    // The sounds to rip: those that have all their data and make a sound, each variant of a sound that has variants.
    // The length analysis finds the silent sequences whose volume isn't 0, and the variants that play nothing.
    const auto sounds_of = [](const Job& job)
    {
        return std::vector<uint32_t>{job.index};
    };
    const auto missing = [&archive, &tool](uint32_t sound)
    {
        return MissingData(*archive, sound, tool.sar_options);
    };
    const std::size_t missing_data = SkipIncomplete(jobs, *archive, sounds_of, missing);
    std::size_t silent = SkipMuted(jobs, *archive, sounds_of);
    std::vector<Job> complete = AddVariants(tool, to_rip, std::move(jobs));
    if (o.lengths && !complete.empty())
    {
        tool.analyze_lengths(complete, std::move(*archive), to_rip.settings, o.jobs);
        archive.reset();
        silent += xsflib::cli::SkipSilent(complete);
    }

    const std::string skipped =
        xsflib::cli::SkippedText({{missing_data, xsflib::cli::kDataMissing}, {silent, xsflib::cli::kNoSound}}, "sound");
    if (complete.empty())
    {
        return {0, skipped};
    }

    // An archive mode's library holds only the files that its sequences play. The cut reads the archive again, with the
    // same group files, when the length analysis took it.
    if (tool.keeps_sequence_data(to_rip))
    {
        if (!archive)
        {
            archive = sar::SoundArchive::Load(to_rip.archive.data, tool.sar_options);
            AddGroupFiles(tool, to_rip, *archive);
        }
        const std::vector<uint32_t> played =
            tool.played_sounds ? tool.played_sounds(to_rip, *archive, complete) : std::vector<uint32_t>{};
        KeepJobsData<Format>(*archive, complete, played, to_rip);
        archive.reset();
    }

    // A sound's variants share its files.
    std::vector<uint32_t> sounds;
    for (const Job& job : complete)
    {
        if (sounds.empty() || sounds.back() != job.index)
        {
            sounds.push_back(job.index);
        }
    }

    const xsflib::psf::Tags common = xsflib::cli::RipTags(o, game_name, tool.format, tool.mode(to_rip));
    const std::optional<std::string> written_lib =
        xsflib::cli::WriteLibrary(out_dir, names, lib_base, tool.build_library(to_rip, sounds, common));
    if (!written_lib)
    {
        return {-1, skipped};
    }
    const std::string& lib_name = *written_lib;

    const auto build_mini = [&tool, &to_rip, &lib_name, &sound_labels](const Job& job, xsflib::psf::Tags tags)
    {
        const auto sound_label = sound_labels.find(job.index);
        if (tool.sound_tag_holds_sound_label && sound_label != sound_labels.end())
        {
            tags[tool.format + "_sound"] = sound_label->second;
        }
        SetRatioTag("volume", job.volume, tags);
        SetRatioTag(tool.tempo_tag, job.tempo_ratio, tags);
        SetRatioTag(tool.pitch_tag, job.pitch, tags);
        if (!job.variables.empty() && !tool.variables_tag.empty())
        {
            tags[tool.variables_tag] = tool.format_variables(job.variables);
        }

        return BuildMini<Format>(job.index, lib_name, std::move(tags), tool.mini_reserved(to_rip, job));
    };
    const int count = xsflib::cli::WriteMinis(out_dir, names, complete, common, xsflib::rip::LengthFrom::kFirstSound,
                                              tool.format + "_sound", build_mini);

    return {count, skipped};
}

// The kind of a sound archive of `flavor` and its version: "CSAR 2.2.0" on the 3DS, which keeps the major version in
// the top byte, or "FSAR 1.2.3" on the Wii U and the Switch.
inline std::string ArchiveVersionText(sar::Flavor flavor, uint32_t version)
{
    const bool ctr = flavor == sar::Flavor::kCtr;
    const uint32_t major = ctr ? version >> 24 : version >> 16 & 0xFF;
    const uint32_t minor = ctr ? version >> 16 & 0xFF : version >> 8 & 0xFF;
    const uint32_t patch = ctr ? version >> 8 & 0xFF : version & 0xFF;

    return std::string(ctr ? "CSAR " : "FSAR ") + std::to_string(major) + "." + std::to_string(minor) + "." +
           std::to_string(patch);
}

// The counts of an archive's sounds of each type (CountSounds): "12 sequences, 1 wave sound, 3 streams".
inline std::string SoundCountsText(const SoundCounts& counts)
{
    return xsflib::Counted(counts.sequences, "sequence", "sequences") + ", " +
           xsflib::Counted(counts.wave_sounds, "wave sound", "wave sounds") + ", " +
           xsflib::Counted(counts.streams, "stream", "streams");
}

// What a sound archive holds (its kind and version, and its counts of sequences, wave sounds and streams), or why it
// can't be read, with the archive reader's `options`. The flavor of `options` names the kind (ArchiveVersionText).
inline std::string DescribeArchive(std::vector<uint8_t> bytes, const sar::Options& options)
{
    try
    {
        const sar::SoundArchive archive = sar::SoundArchive::Load(std::move(bytes), options);

        return ArchiveVersionText(options.flavor, archive.Version()) + ", " + SoundCountsText(CountSounds(archive)) +
               (archive.Truncated() ? ", truncated" : "");
    }
    catch (const std::exception& e)
    {
        return std::string("can't be read: ") + e.what();
    }
}

// Prints the lines of --list for a game's sound archives `archives` to the output stream (xsflib::cli::Output), a line
// each: the archive's path and size, and what it holds (`describe`, such as DescribeArchive), or that `read_file`
// can't read it.
template <typename ReadFile>
void ListArchives(const std::vector<std::string>& archives, const ReadFile& read_file,
                  const std::function<std::string(std::vector<uint8_t>)>& describe)
{
    for (const std::string& path : archives)
    {
        std::vector<uint8_t> bytes;
        const bool read = read_file(path, bytes);
        const std::size_t size = bytes.size();
        const std::string held = read ? describe(std::move(bytes)) : "can't be read";
        std::fprintf(xsflib::cli::Output(), "  %s: %zu bytes, %s\n", path.c_str(), size, held.c_str());
    }
}

// Rips a game's sound archives `archives`, or the one --archive names, into a folder each in `out_dir`. Each starts as
// `common` with the archive's file and its group files among the game's files at `game_paths` (GroupsOfGame).
// `read_file` reads a file of the game. `check`, if set, may reject an archive: it reports why and returns false. Each
// archive's folder takes its registry of file names from `registries`. Returns the exit code.
template <typename Format, typename Rip, typename ReadFile, typename Paths>
int RipArchives(const ArchiveRipTool<Format, Rip>& tool, const std::string& input, const std::filesystem::path& out_dir,
                const std::vector<std::string>& archives, const Rip& common, const ReadFile& read_file,
                const Paths& game_paths, const std::string& game_name, const xsflib::cli::RipOptions& o,
                xsflib::cli::FileNameRegistries& registries,
                const std::function<bool(const std::string& path, const std::vector<uint8_t>& bytes)>& check = {})
{
    const std::vector<std::string> folders = xsflib::rip::ArchiveFolders(archives);
    std::size_t matched = 0;
    const auto rip_one = [&](std::size_t a, const std::string& path, std::vector<uint8_t> bytes) -> long long
    {
        Rip to_rip = common;
        to_rip.archive.path = path;
        to_rip.archive.data = std::move(bytes);
        if (check && !check(path, to_rip.archive.data))
        {
            return -1;
        }

        to_rip.groups = GroupsOfGame<typename Format::FileChunk>(to_rip.archive.data, path, game_paths, read_file,
                                                                 tool.sar_options);

        // Each archive's set goes in a folder of its own.
        const std::filesystem::path archive_dir = out_dir / folders[a];
        const RippedArchive ripped =
            RipArchive(tool, archive_dir,
                       xsflib::cli::NamesIn(registries, archive_dir, tool.library_extension, tool.mini_extension),
                       game_name + " " + folders[a], std::move(to_rip), game_name, o, matched);
        if (ripped.minis >= 0 && ripped.picked)
        {
            std::fprintf(
                xsflib::cli::Progress(), "%s\n",
                xsflib::cli::RipSummary(path, static_cast<std::size_t>(ripped.minis), tool.mini_word, ripped.skipped)
                    .c_str());
        }

        return ripped.minis;
    };

    const xsflib::cli::ArchivesRipped ripped = xsflib::cli::RipEachArchive(archives, o, read_file, rip_one, matched);
    if (ripped.exit_code)
    {
        return *ripped.exit_code;
    }

    xsflib::cli::ReportRip(input, out_dir, ripped.minis, tool.mini_word, "");

    return ripped.failed ? 1 : 0;
}

// Rips the loose sound archive `input` into `out_dir`, with `to_rip`'s settings. `names` is the registry of file names
// for `out_dir`. `describe` gives what an archive holds, for --list. `notice` comes before the rip. Returns the exit
// code.
template <typename Format, typename Rip>
int RipLooseArchive(const ArchiveRipTool<Format, Rip>& tool, const std::string& input,
                    const std::filesystem::path& out_dir, const xsflib::cli::RipOptions& o,
                    xsflib::rip::FileNames& names, Rip to_rip,
                    const std::function<std::string(std::vector<uint8_t>)>& describe, const std::string& notice = "")
{
    namespace fs = std::filesystem;
    using FileChunk = typename Format::FileChunk;

    const fs::path path = xsflib::rip::InputPath(input);
    const std::string file_name = path.filename().string();
    if (const int refused = xsflib::cli::RefuseLooseArchiveOptions(input, o))
    {
        return refused;
    }

    to_rip.archive.path = file_name;
    if (!xsflib::psf::ReadWholeFile(path.string(), to_rip.archive.data))
    {
        std::fprintf(stderr, "error: %s: can't read it\n", input.c_str());
        return 1;
    }
    if (o.list)
    {
        std::fprintf(xsflib::cli::Output(), "%s: a sound archive, %s\n", input.c_str(),
                     describe(to_rip.archive.data).c_str());
        return 0;
    }

    // The group files in the archive's folder and the folders below it, and in the SARC archives in its folder.
    to_rip.groups = GroupsInFolder<FileChunk>(to_rip.archive.data, path.parent_path(), tool.sar_options);

    std::fprintf(stderr, "%s", notice.c_str());
    const std::string game_name = o.game_name.empty() ? xsflib::rip::NameOfInput(input) : o.game_name;
    std::size_t matched = 0;
    const RippedArchive ripped = RipArchive(tool, out_dir, names, game_name, std::move(to_rip), game_name, o, matched);
    if (ripped.minis < 0)
    {
        return 1;
    }
    if (matched == 0 && (!o.only_text.empty() || o.bgm))
    {
        return NoSoundMatches(o.only_text, o.bgm);
    }

    // An archive without sequences, such as one that holds only streams and wave sounds, has nothing to rip.
    xsflib::cli::ReportRip(input, out_dir, static_cast<std::size_t>(ripped.minis), tool.mini_word, ripped.skipped);

    return 0;
}

} // namespace ntdlib::rip
