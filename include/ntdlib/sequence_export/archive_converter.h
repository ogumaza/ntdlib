// SPDX-License-Identifier: MIT

// The command line of a converter of NintendoWare's sound archives, on the command-line frame (frame.h). A converter
// for the 3DS, the Wii U or the Switch reads CSAR and FSAR archives with sar. A converter for the Wii reads RSAR
// archives with rsar. Each converter gives its name, its version line, the parts of its help that differ (UsageText)
// and its console's settings (consoles.h). MakeArchiveConverter makes the frame's converter of its archives. A program
// that sets more of the frame's hooks, or takes other inputs too, starts from that converter. jaudio/archive_games.h
// runs a converter that takes the start-up archives of JAudio games too.

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "xsflib/cli/help.h"

#include "ntdlib/sar/formats.h"
#include "ntdlib/sequence_export/convert.h"
#include "ntdlib/sequence_export/frame.h"
#include "ntdlib/sequence_export/performance.h"
#include "ntdlib/sequence_export/settings.h"
#include "ntdlib/sequence_export/sfz.h"
#include "ntdlib/sound_pieces.h"

namespace ntdlib::sequence_export
{

// A converter of sound archives of type Archive: sar::SoundArchive or rsar::SoundArchive.
template <typename Archive>
struct ArchiveConverter
{
    std::string program;      // the program's name, such as "xyz2midi"
    std::string version_line; // what --version prints, such as "xyz2midi 1.0.2"

    // The parts of the help that differ (UsageText). `description` gives the paragraphs that describe what the program
    // does. `extension` is that of the archives, such as ".bxsar". `seed_help` is the text of --seed N. `options` are
    // the help of the program's options (`option`). They come after --var, and after --voices where the console has a
    // voice count (Settings::voice_limit).
    std::vector<std::string> description;
    std::string extension;
    std::string seed_help = "initial game PRNG state (default 0x12345678)";
    std::vector<xsflib::cli::HelpOption> options;

    // The console's settings for the archive reader, the performer and the conversion.
    Settings settings;

    // Whether to add the group files that the game keeps beside an archive, as on the Wii U and the Switch.
    bool group_files = false;

    // Reads the program's options. Every program on the frame takes --var.
    OptionHandler<PerformOptions> option = VarOption<PerformOptions>;
};

// Reads the sound archive in `bytes`, named `name`, and prints its warnings: a truncated archive, a damaged name table,
// and each group that can't be read. A CSAR or FSAR archive takes the read options in `settings` (Settings::archive).
template <typename Archive>
Archive LoadArchive(std::vector<uint8_t> bytes, const std::string& name, const Settings& settings)
{
    const std::size_t file_size = bytes.size();
    Archive archive = [&]
    {
        if constexpr (std::is_same_v<Archive, sar::SoundArchive>)
        {
            return Archive::Load(std::move(bytes), settings.archive);
        }
        else
        {
            return Archive::Load(std::move(bytes));
        }
    }();

    // A program's macOS app reports a truncated archive when it finds this warning.
    if (archive.Truncated())
    {
        std::fprintf(stderr,
                     "warning: %s is truncated (%zu bytes): sounds whose data is missing are skipped, and notes whose "
                     "waves are missing are silent\n",
                     name.c_str(), file_size);
    }
    if (archive.NamesDamaged())
    {
        // sar::SoundArchive::Load names sequences after the labels in their files.
        const char* names = std::is_same_v<Archive, sar::SoundArchive> ? "its sequences are named after their labels "
                                                                         "where they have them, and other sounds by "
                                                                         "number"
                                                                       : "its sounds are named by number";
        std::fprintf(stderr, "warning: %s has a damaged name table: %s\n", name.c_str(), names);
    }
    if constexpr (std::is_same_v<Archive, sar::SoundArchive>)
    {
        for (const std::string& group_error : archive.GroupErrors())
        {
            std::fprintf(stderr, "warning: %s\n", group_error.c_str());
        }
    }

    return archive;
}

// Adds the files of `archive`'s external groups, found beside `input` as <group>.bcgrp on the 3DS or <group>.bfgrp on
// the Wii U and the Switch (sar::GroupFileName), or in a userManagementFiles folder there. While a group is still
// missing, adds the archive's group files in the .sarc files beside `input` too (see SoundArchive::MatchesGroupFile).
// Warns about a file that isn't a group file, and when no group's file is found. `name` names the archive in the
// warnings. A group file found by its group's name keeps the group (SoundArchive::GroupFileGroups). AddGroupFiles has
// to run before the archive's banks are read. Returns how many group files it added.
int AddGroupFiles(sar::SoundArchive& archive, const std::filesystem::path& input, const std::string& name);

// Reads the sound archive at `input`, named `name`, with `settings`, and prints its warnings (LoadArchive). With
// `group_files`, adds the group files that the game keeps beside the archive. Returns nothing if the archive can't be
// read.
template <typename Archive>
std::optional<Archive> OpenArchive(const std::filesystem::path& input, const std::string& name,
                                   const Settings& settings, bool group_files)
{
    std::optional<std::vector<uint8_t>> bytes = ReadFile(input);
    if (!bytes)
    {
        return std::nullopt;
    }

    Archive archive = LoadArchive<Archive>(std::move(*bytes), name, settings);
    if constexpr (std::is_same_v<Archive, sar::SoundArchive>)
    {
        if (group_files)
        {
            AddGroupFiles(archive, input, name);
        }
    }

    return archive;
}

// The options of `archive_converter` beyond those of the frame: --voices where the console has a voice count
// (Settings::voice_limit), then the program's options. `archive_converter` has to outlive the handler.
template <typename Archive>
OptionHandler<PerformOptions> ArchiveOptions(const ArchiveConverter<Archive>& archive_converter)
{
    const ArchiveConverter<Archive>* c = &archive_converter;

    return [c](const std::string& option, OptionReader& reader, PerformOptions& perform)
    {
        if (c->settings.voice_limit > 0 && VoicesOption(option, reader, perform))
        {
            return true;
        }

        return c->option && c->option(option, reader, perform);
    };
}

// The archive's sequences, in the order of its sounds.
template <typename Archive>
std::vector<Sequence> ArchiveSequences(const Archive& archive)
{
    std::vector<Sequence> sequences;
    for (uint32_t i = 0; i < archive.Sounds().size(); i++)
    {
        const auto& s = archive.Sounds()[i];
        if (s.type == decltype(s.type)::kSequence)
        {
            sequences.push_back({i, s.name});
        }
    }

    return sequences;
}

// The archive's sequences, in the order of its sounds, with each of `pieces`, the archive's pieces of several sequences
// (sound_pieces.h), in the place of its first sequence. The entry of a piece takes the name of the piece and the labels
// of its sequences. Its other sequences leave the list.
template <typename Archive>
std::vector<Sequence> ArchiveSequences(const Archive& archive, std::span<const SoundPiece> pieces)
{
    std::set<std::size_t> later;
    for (const SoundPiece& piece : pieces)
    {
        if (!piece.sounds.empty())
        {
            later.insert(piece.sounds.begin() + 1, piece.sounds.end());
        }
    }

    std::vector<Sequence> sequences;
    for (Sequence& sequence : ArchiveSequences(archive))
    {
        if (later.contains(sequence.index))
        {
            continue;
        }

        if (const SoundPiece* piece = PieceStartingAt(pieces, sequence.index))
        {
            sequence.name = piece->name;
            for (const uint32_t sound : piece->sounds)
            {
                sequence.labels.push_back(archive.Sounds()[sound].name);
            }
        }

        sequences.push_back(std::move(sequence));
    }

    return sequences;
}

// The frame's converter of the archives of `archive_converter`: it reads an archive (OpenArchive) and converts its
// sequences with the console's settings. `archive_converter` has to outlive the converter.
template <typename Archive>
Converter<PerformOptions, Archive, Conversion> MakeArchiveConverter(const ArchiveConverter<Archive>& archive_converter)
{
    const ArchiveConverter<Archive>* c = &archive_converter;
    Converter<PerformOptions, Archive, Conversion> converter;
    converter.program = c->program;
    converter.version_line = c->version_line;
    converter.input_word = "archive";
    converter.folder_message = "a folder, not a sound archive";
    converter.samples_folder = kSfzSamplesFolder;
    converter.description = c->description;
    converter.usage_inputs = "<archive" + c->extension + "> [<archive" + c->extension + "> ...]";
    converter.input_help = "archive";
    converter.seed_help = c->seed_help;
    converter.options = {kVarHelp};
    if (c->settings.voice_limit > 0)
    {
        const std::vector<xsflib::cli::HelpOption> voices = VoicesHelp(c->settings.voice_limit);
        converter.options.insert(converter.options.end(), voices.begin(), voices.end());
    }

    converter.options.insert(converter.options.end(), c->options.begin(), c->options.end());
    converter.option = ArchiveOptions(*c);
    converter.open = [c](const std::filesystem::path& input, const std::string& name)
    {
        return OpenArchive<Archive>(input, name, c->settings, c->group_files);
    };
    converter.sequences = [](const Archive& archive)
    {
        return ArchiveSequences(archive);
    };
    converter.convert = [c](Archive& archive, std::size_t index, const PerformOptions& perform)
    {
        return ConvertSequence(archive, static_cast<uint32_t>(index), perform, c->settings, c->program);
    };

    return converter;
}

// The help of `archive_converter`, in the frame's layout (HelpOf): its description, the usage line, where the files
// go, and the options.
template <typename Archive>
std::string UsageText(const ArchiveConverter<Archive>& archive_converter)
{
    return HelpOf(MakeArchiveConverter(archive_converter));
}

// Runs the command line of `archive_converter` with `argc` and `argv`. Returns the exit status for main() to return.
template <typename Archive>
int RunArchiveConverter(int argc, char** argv, const ArchiveConverter<Archive>& archive_converter)
{
    const Converter<PerformOptions, Archive, Conversion> converter = MakeArchiveConverter(archive_converter);
    const auto run = [&converter](const std::vector<std::string>& args)
    {
        return Run(args, converter);
    };

    return RunMain(argc, argv, run);
}

} // namespace ntdlib::sequence_export
