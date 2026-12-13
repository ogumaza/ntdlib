// SPDX-License-Identifier: MIT

// The command-line frame of a converter: UTF-8 arguments and paths, files, the console on Windows, the options, the
// help, the batch of inputs with their output folders, and the lines that report a conversion. A program's macOS app
// reads those lines. A converter supplies its name, the parts of its help, its words and messages, its extra options,
// and how it reads an input and converts a sequence (Converter). The frame reads the command line with xsflib's
// ParseArguments and builds the help with xsflib's HelpText, by the standard of xsflib's docs/command-line.md: a bad
// command line gives exit code 2, and the help after a command line without inputs goes to stderr.

#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <functional>
#include <limits>
#include <optional>
#include <regex>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

#include "seqlib/file_name.h"
#include "xsflib/ascii.h"
#include "xsflib/cli/help.h"
#include "xsflib/cli/progress_ticker.h"
#include "xsflib/cli/tool.h"
#include "xsflib/console.h"
#include "xsflib/elapsed.h"
#include "xsflib/files.h"
#include "xsflib/known_bugs.h"
#include "xsflib/text.h"

#include "ntdlib/sequence_export/performance.h"

namespace ntdlib::sequence_export
{

// UTF-8 paths and whole numbers (xsflib's files.h and text.h).
using xsflib::ParseInteger;
using xsflib::PathFromUtf8;
using xsflib::Utf8;

// Reads a file. Returns nothing if it can't be opened.
std::optional<std::vector<uint8_t>> ReadFile(const std::filesystem::path& path);

// Writes `data` to a file. Checks for errors after closing, when the final buffered bytes are flushed, and names the
// file in any std::runtime_error.
void WriteFile(const std::filesystem::path& path, std::span<const uint8_t> data);

// Writes `text` verbatim. Throws std::runtime_error if the write fails.
void WriteFile(const std::filesystem::path& path, const std::string& text);

// Lowercases the ASCII letters in a name to detect file name collisions on Windows and macOS (xsflib's AsciiLower).
using xsflib::AsciiLower;

// Seconds as minutes and seconds, like 1:05.3.
std::string Duration(double seconds);

// Prints the sequence's duration, loop, channel/preset/sample counts, approximations, the known bugs of the driver
// that the conversion fixed (where the performance has fixed_bugs), and warnings. `c` is a program's Conversion: its
// performance, channels, samples and warnings.
template <typename Conversion>
void PrintConversion(const std::string& name, const Conversion& c)
{
    const auto& p = c.performance;
    std::string loop;
    if (p.loop)
    {
        loop = p.loops > 1 ? ", looped " + std::to_string(p.loops) + " times" : ", loops";
    }
    else if (p.holds)
    {
        loop = ", holds until stopped";
    }
    else if (p.truncated)
    {
        loop = ", cut at the time limit";
    }

    std::printf("  %-28s %8s%s, %d channels, %zu presets, %zu samples\n", name.c_str(), Duration(p.seconds).c_str(),
                loop.c_str(), c.channels, p.presets.size(), c.samples);
    for (const auto& [what, n] : p.approximations)
    {
        std::printf("      approximated: %s (%u)\n", what.c_str(), n);
    }
    if constexpr (requires { p.fixed_bugs; })
    {
        for (const xsflib::KnownBug& bug : p.fixed_bugs)
        {
            std::printf("      fixed: %.*s\n", static_cast<int>(bug.description.size()), bug.description.data());
        }
    }
    for (const std::string& w : c.warnings)
    {
        std::printf("      warning: %s\n", w.c_str());
    }
}

// The command-line arguments as UTF-8 (xsflib's console.h).
using xsflib::console::Arguments;

// The body of a program's main(), on xsflib's RunTool. RunMain runs `run` on the command-line arguments as UTF-8 and
// returns its exit status. RunMain reports an exception that escapes `run` as "error: <what>" and returns 1. A console
// window that Windows opened for the program alone stays open until the user presses Enter, with xsflib's prompt.
int RunMain(int argc, char** argv, const std::function<int(const std::vector<std::string>&)>& run);

// Command-line options. `perform` holds the program's options for playing a sequence. --loops and --seed set its
// `loops` and `seed`. Where `perform` has a member `known_bugs`, --fix-driver-bugs sets it to KnownBugSetting::kFix.
template <typename Perform>
struct Options
{
    std::vector<std::string> archives; // the inputs
    std::string output;                // override the output directory beside the archive
    std::string only;
    bool list = false;
    bool quiet = false;
    std::optional<uint32_t> seed; // the value of --seed, when the command line gives one (OptionsWithPerform)
    Perform perform;
};

// The options of `options` for a converter whose options to play a sequence are a `Perform`, such as a second
// converter of a program. --loops, --seed, --fix-driver-bugs and --voices carry over, each where `Perform` has the
// member. --seed carries over only when the command line gives it: the default seeds of the two may differ. The other
// options of the program don't.
template <typename Perform, typename From>
Options<Perform> OptionsWithPerform(const Options<From>& options)
{
    Options<Perform> converted;
    converted.archives = options.archives;
    converted.output = options.output;
    converted.only = options.only;
    converted.list = options.list;
    converted.quiet = options.quiet;
    converted.seed = options.seed;
    converted.perform.loops = options.perform.loops;
    if (options.seed)
    {
        converted.perform.seed = *options.seed;
    }

    if constexpr (requires {
                      converted.perform.known_bugs;
                      options.perform.known_bugs;
                  })
    {
        converted.perform.known_bugs = options.perform.known_bugs;
    }

    if constexpr (requires {
                      converted.perform.voice_limit;
                      options.perform.voice_limit;
                  })
    {
        converted.perform.voice_limit = options.perform.voice_limit;
    }

    return converted;
}

// Thrown by OptionReader::Value when the command line ends before the value of an option. The frame then reports the
// missing value with xsflib's message.
class MissingValue : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};

// Reads the value of an option from the argument after it, through xsflib's OptionValue.
class OptionReader
{
public:
    // Reads the value of `option`, the argument that `value` belongs to.
    OptionReader(std::string option, xsflib::cli::OptionValue& value);

    // The option's value. Throws MissingValue if no argument follows the option.
    std::string Value();

    // Parses an integer no greater than `max`, in decimal or hexadecimal with a 0x prefix.
    uint32_t Number(uint32_t max);

    // Parses a count from 1 to `max` the way Number does, or the word "off" as 0.
    uint32_t CountOrOff(uint32_t max);

private:
    // Parses `value` as Number does, from `min` to `max`. A value that isn't a number names `expected`.
    uint32_t Parse(const std::string& value, uint32_t min, uint32_t max, const std::string& expected) const;

    std::string option_;
    xsflib::cli::OptionValue& value_;
};

// Parses the value N=V of `option`: an index N from 0 to `max_index` and a number V from `min` to `max`. Throws
// std::runtime_error, naming the option, for another form or a number out of range.
std::pair<uint8_t, int64_t> ParseAssignment(const std::string& option, const std::string& value, int64_t max_index,
                                            int64_t min, int64_t max);

// Reads --var N=V into `perform.variables`: player variables 0-15 and global variables 16-31, each from -32768 to
// 32767. Returns false for any other option. `perform` is sequence_export's PerformOptions or a program's struct with
// the same member.
template <typename Perform>
bool VarOption(const std::string& option, OptionReader& reader, Perform& perform)
{
    if (option != "--var")
    {
        return false;
    }

    const auto [index, number] = ParseAssignment(option, reader.Value(), 31, std::numeric_limits<int16_t>::min(),
                                                 std::numeric_limits<int16_t>::max());
    perform.variables[index] = static_cast<int16_t>(number);

    return true;
}

// Reads --voices N, from 1 to kMaxVoiceLimit (performance.h), or --voices off into `perform.voice_limit`, with off as
// 0. Returns false for any other option. `perform` is sequence_export's PerformOptions or a program's struct with the
// same member.
template <typename Perform>
bool VoicesOption(const std::string& option, OptionReader& reader, Perform& perform)
{
    if (option != "--voices")
    {
        return false;
    }

    perform.voice_limit = static_cast<int>(reader.CountOrOff(kMaxVoiceLimit));

    return true;
}

// Reads one of a program's extra options into `perform`. Returns false for any other option. Throws
// std::runtime_error for a bad value: the frame prints "error: <what>" and gives exit code 2.
template <typename Perform>
using OptionHandler = std::function<bool(const std::string& option, OptionReader& reader, Perform& perform)>;

// The help of --loops, which the frame reads for every program.
inline const xsflib::cli::HelpOption kLoopsHelp{
    "--loops N",
    "repeat the main loop N times (default 1); MIDI loop markers are included for players that support them"};

// The help of --fix-driver-bugs. The frame reads the option for every program, and sets the member `known_bugs`
// (xsflib/known_bugs.h) of the options that have one.
inline const xsflib::cli::HelpOption kFixDriverBugsHelp{
    "--fix-driver-bugs",
    "fix the known bugs of the game's sound driver (default: convert them as the game plays them)"};

// The help of --var (VarOption).
inline const xsflib::cli::HelpOption kVarHelp{
    "--var N=V",
    "set variable N (0-15 player, 16-31 global) to V before each sequence starts; repeat for more variables"};

// The help of --voices (VoicesOption), for a console whose game has `voices` voices unless it sets another count.
std::vector<xsflib::cli::HelpOption> VoicesHelp(int voices);

// Takes the option `option`, one of the frame's or one that `extra` reads, into `o`. `reader` reads its value.
// Returns false for any other option. Throws std::runtime_error for a bad value, and MissingValue for a missing one.
template <typename Perform>
bool TakeOption(const std::string& option, OptionReader& reader, Options<Perform>& o,
                const OptionHandler<Perform>& extra)
{
    if (option == "--output" || option == "-o")
    {
        o.output = reader.Value();
    }
    else if (option == "--only")
    {
        o.only = reader.Value();
        xsflib::cli::CompilePattern(option, o.only); // a bad pattern is a bad value
    }
    else if (option == "--loops")
    {
        o.perform.loops = std::max(1, static_cast<int>(reader.Number(std::numeric_limits<int>::max())));
    }
    else if (option == "--seed")
    {
        o.seed = reader.Number(std::numeric_limits<uint32_t>::max());
        o.perform.seed = *o.seed;
    }
    else if (option == "--fix-driver-bugs")
    {
        if constexpr (requires { o.perform.known_bugs; })
        {
            o.perform.known_bugs = xsflib::KnownBugSetting::kFix;
        }
    }
    else if (extra && extra(option, reader, o.perform))
    {
        // One of the program's extra options.
    }
    else if (option == "--list")
    {
        o.list = true;
    }
    else if (option == "--quiet" || option == "-q")
    {
        o.quiet = true;
    }
    else
    {
        return false;
    }

    return true;
}

// A sequence of an input: its index there, and its name. A piece of several sequences that play together also gives
// their labels (ConvertTogether in convert.h). --only picks the piece by its name or by any of its labels.
struct Sequence
{
    std::size_t index = 0;
    std::string name;
    std::vector<std::string> labels = {};
};

// The sequences of `sequences` whose names or labels `only` matches, in order (ConvertInput).
std::vector<Sequence> MatchingSequences(std::vector<Sequence> sequences, const std::regex& only);

// Prints the names of `selected` for --list. With `several` inputs, the list starts with the input's name `name`, and
// the names are indented.
void ListSequences(const std::string& name, const std::vector<Sequence>& selected, bool several);

// Prints, for --list, the label of one of an input's output folders and the names of `selected` in it, indented under
// the label. With `several` inputs, the lines are indented one step more, under the input's name.
void ListFolder(const std::string& label, const std::vector<Sequence>& selected, bool several);

// Thrown by a conversion for a sequence that the input alone can't convert, such as a sound that plays the instruments
// of whichever scene the game has loaded. ConvertAll lists the sequence as not converted, and it doesn't count as a
// failure.
class NotConverted : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};

// Converts the selected sequences to `out_dir` and reports each result unless `quiet` is set. With `quiet`, each
// warning of a sequence prints to stderr as "warning: NAME: text". `convert` converts a sequence by its index. The SFZ
// files' shared samples go in sfz/<samples_folder>. A sequence that fails gets "error: NAME: text" on stderr, quiet or
// not. A sequence whose conversion throws NotConverted gets "warning: NAME: not converted: text" there and isn't a
// failure. Returns the failure count. Unless `quiet` is set, a line such as "  converting SEQ_BGM (3 of 40)" comes
// whenever no line has come for `progress_interval`: the conversion of one sequence can take a minute. An interval of
// zero turns these lines off.
template <typename Conversion>
int ConvertAll(const std::vector<Sequence>& selected, const std::filesystem::path& out_dir, bool quiet,
               const std::string& samples_folder, const std::function<Conversion(std::size_t index)>& convert,
               std::chrono::steady_clock::duration progress_interval = xsflib::cli::kProgressInterval)
{
    int failed = 0;
    int not_converted = 0;
    std::set<std::string> used_names = {samples_folder}; // lowercase names for collision checks on Windows and macOS
    std::set<std::string> samples_written;
    const std::filesystem::path sfz_dir = out_dir / "sfz";
    const auto start = std::chrono::steady_clock::now();
    std::atomic<std::size_t> current{0}; // the sequence that converts, as an index of `selected`
    const auto converting = [&selected, &current]
    {
        const std::size_t i = current;
        return "  converting " + selected[i].name + " (" + std::to_string(i + 1) + " of " +
               std::to_string(selected.size()) + ")";
    };
    const auto interval = quiet || selected.empty() ? std::chrono::steady_clock::duration::zero() : progress_interval;
    xsflib::cli::ProgressTicker ticker(stdout, interval, converting);
    for (std::size_t i = 0; i < selected.size(); i++)
    {
        current = i;
        const Sequence& sequence = selected[i];
        const std::string& name = sequence.name;
        try
        {
            const Conversion c = convert(sequence.index);

            // Disambiguate names that differ only in case, and the reserved SFZ samples directory name.
            std::string base = seqlib::SafeFileName(name);
            while (!used_names.insert(xsflib::AsciiLower(base)).second)
            {
                base += "_" + std::to_string(sequence.index);
            }

            WriteFile(out_dir / PathFromUtf8(base + ".mid"), c.midi);
            WriteFile(out_dir / PathFromUtf8(base + ".sf2"), c.sf2);

            // Write SFZ files to each sequence's directory and samples to the shared directory. Sequences with no
            // playing tracks produce no SFZ files.
            const std::filesystem::path sequence_dir = sfz_dir / PathFromUtf8(base);
            const std::filesystem::path samples_dir = sfz_dir / PathFromUtf8(samples_folder);
            for (const auto& f : c.sfz.files)
            {
                std::filesystem::create_directories(sequence_dir);
                WriteFile(sequence_dir / PathFromUtf8(f.name), f.text);
            }

            for (const auto& sample : c.sfz.samples)
            {
                if (samples_written.contains(sample.name))
                {
                    continue; // already written for another sequence
                }

                std::filesystem::create_directories(samples_dir);
                WriteFile(samples_dir / PathFromUtf8(sample.name), sample.wav);
                samples_written.insert(sample.name);
            }

            // --quiet silences the report of a sequence. Its warnings still print, on stderr.
            if (!quiet)
            {
                ticker.Report([&name, &c] { PrintConversion(name, c); });
            }
            else
            {
                for (const std::string& w : c.warnings)
                {
                    std::fprintf(stderr, "warning: %s: %s\n", name.c_str(), w.c_str());
                }
            }
        }
        catch (const NotConverted& e)
        {
            not_converted++;
            std::fprintf(stderr, "warning: %s: not converted: %s\n", name.c_str(), e.what());
        }
        catch (const std::exception& e)
        {
            failed++;
            std::fprintf(stderr, "error: %s: %s\n", name.c_str(), e.what());
        }
    }

    if (!quiet)
    {
        const double secs = xsflib::SecondsSince(start);
        const std::size_t converted = selected.size() - static_cast<std::size_t>(failed + not_converted);
        if (not_converted == 0)
        {
            std::printf("done: %zu converted, %d failed, %.1f s\n", converted, failed, secs);
        }
        else
        {
            std::printf("done: %zu converted, %d not converted, %d failed, %.1f s\n", converted, not_converted, failed,
                        secs);
        }
    }

    return failed;
}

// The parts of a converter's help that differ from program to program (HelpOf). Each text of an option follows xsflib's
// docs/command-line.md: a text of one sentence has no final period.
struct ConverterHelp
{
    // The paragraphs of the program, after the usage line.
    std::vector<std::string> description;

    // What follows "usage: <program> [options] " on the usage line, such as "<archive.bxsar> [<archive.bxsar> ...]".
    std::string usage_inputs = "<input> [<input> ...]";

    // The inputs in the help of -o: "put the files in DIR (one <input_help> only)".
    std::string input_help = "input";

    // The pattern in the help of --only: "(for example --only <only_example>)".
    std::string only_example = "BGM";

    // The text of --seed N.
    std::string seed_help = "initial game random state";

    // The options of the program, in their order in the help, after --seed: --var and --voices where the program
    // takes them, then the others.
    std::vector<xsflib::cli::HelpOption> options;
};

// What a converter gives the frame. `Source` is what it reads from an input, such as a sound archive, and `Conversion`
// is a sequence's files and report (see ConvertAll and PrintConversion). The parts of the help come from
// ConverterHelp.
template <typename Perform, typename Source, typename Conversion>
struct Converter : ConverterHelp
{
    std::string program;        // the program's name. An input's output folder is <input>_<program> beside it.
    std::string version_line;   // the program's name and its version, such as "xyz2midi 1.0.0", for --version
    std::string input_word;     // the word of the usage line, such as "archive", in the error of -o with several inputs
    std::string folder_message; // after "error: <input>: " for a folder, such as "a folder, not a sound archive"
    bool reads_folders = false; // the program reads folders as inputs, such as the folder of a ROM set's chips
    std::string samples_folder; // the SFZ files' shared folder of samples, in the sfz folder

    // Reads the program's extra options, if it has any.
    OptionHandler<Perform> option;

    // Runs once the command line is read, with its options, if set. It may keep what it requires of them, such as the
    // options of another converter of the program (OptionsWithPerform). It throws std::runtime_error for options that
    // don't go together: the frame then prints "error: <what>" and gives exit code 2.
    std::function<void(const Options<Perform>& options)> check_options;

    // Runs once the options are checked, before the first input, if set.
    std::function<void()> before_inputs;

    // Reads `input`, named `name`, and prints its warnings. Returns nothing if it can't be read: the frame then reports
    // the failure. Throws for an input that isn't one the program reads.
    std::function<std::optional<Source>(const std::filesystem::path& input, const std::string& name)> open;

    // The sequences of `source` that the program can convert, in order.
    std::function<std::vector<Sequence>(const Source& source)> sequences;

    // Sets the performance options for the input's sequences, if set. It runs after the input's report line.
    std::function<void(const std::filesystem::path& input, const Source& source, const Options<Perform>& options,
                       Perform& perform)>
        prepare;

    // Converts sequence `index` of `source`.
    std::function<Conversion(Source& source, std::size_t index, const Perform& perform)> convert;
};

// The folder that `input`, the path of a folder, names (ConvertInput). The path may end in a separator, "." or "..".
std::filesystem::path FolderPath(std::filesystem::path input);

// Throws std::runtime_error when `out_dir` is the output folder of an earlier input in `used_folders` (ConvertInput).
// `used_folders` maps output folders to the inputs written there.
void CheckOutputFolder(const std::filesystem::path& out_dir,
                       const std::vector<std::pair<std::filesystem::path, std::string>>& used_folders);

// The name of a new output folder in an input's output folder: `base`, or `base` with "_2", "_3" and so on where
// `folders` contains it already, without regard to case. Adds the name to `folders`.
std::string UniqueFolder(const std::string& base, std::set<std::string>& folders);

// Makes the output folder `folder` in `out_dir` for the `count` sequences of the input that `label` names, and reports
// it unless `quiet`. Returns the folder's path.
std::filesystem::path MakeOutputFolder(const std::filesystem::path& out_dir, const std::string& folder,
                                       const std::string& label, std::size_t count, bool quiet);

// Converts or lists the selected sequences in `path`. Returns 1 on any failure, otherwise 0. If `several` is set, the
// listings start with the input's name. `used_folders` maps output directories to inputs already processed. Throws for
// corrupt data, directory creation failure or a conflicting output directory.
template <typename Perform, typename Source, typename Conversion>
int ConvertInput(const std::string& path, const Options<Perform>& options, const std::regex& only, bool several,
                 std::vector<std::pair<std::filesystem::path, std::string>>& used_folders,
                 const Converter<Perform, Source, Conversion>& converter)
{
    std::filesystem::path input = PathFromUtf8(path);

    // Some systems allow opening directories as empty files. Report those explicitly.
    std::error_code error;
    if (std::filesystem::is_directory(input, error))
    {
        if (!converter.reads_folders)
        {
            std::fprintf(stderr, "error: %s: %s\n", path.c_str(), converter.folder_message.c_str());
            return 1;
        }

        input = FolderPath(std::move(input));
    }

    const std::string name = Utf8(input.filename());
    std::optional<Source> source = converter.open(input, name);
    if (!source)
    {
        std::fprintf(stderr, "error: %s: can't read it\n", path.c_str());
        return 1;
    }

    const std::vector<Sequence> selected = MatchingSequences(converter.sequences(*source), only);
    if (options.list)
    {
        ListSequences(name, selected, several);
        return 0;
    }

    if (selected.empty())
    {
        std::fprintf(stderr, "error: %s: no sequences%s\n", name.c_str(), options.only.empty() ? "" : " match");
        return 1;
    }

    const std::filesystem::path out_dir =
        options.output.empty()
            ? input.parent_path() / PathFromUtf8(seqlib::SafeFileName(Utf8(input.stem()) + "_" + converter.program))
            : PathFromUtf8(options.output);

    CheckOutputFolder(out_dir, used_folders);
    std::filesystem::create_directories(out_dir);
    used_folders.emplace_back(out_dir, name);
    if (!options.quiet)
    {
        std::printf("%s: %zu sequences -> %s\n", name.c_str(), selected.size(), Utf8(out_dir).c_str());
    }

    Perform perform = options.perform;
    if (converter.prepare)
    {
        converter.prepare(input, *source, options, perform);
    }

    auto convert = [&](std::size_t index)
    {
        return converter.convert(*source, index, perform);
    };

    return ConvertAll<Conversion>(selected, out_dir, options.quiet, converter.samples_folder, convert) > 0 ? 1 : 0;
}

// Converts an input that another of the program's converters reads, as ConvertInput does, with the options that Run
// parsed. Returns nothing for an input of Run's converter.
template <typename Perform>
using OtherInput = std::function<std::optional<int>(
    const std::string& path, const Options<Perform>& options, const std::regex& only, bool several,
    std::vector<std::pair<std::filesystem::path, std::string>>& used_folders)>;

// The help of a converter, from the parts in `help`, in the layout of xsflib's HelpText: the usage line, the
// paragraphs of the program, the paragraph of the frame (where the files go, and drag and drop), and the options in
// the order of xsflib's docs/command-line.md. `program` is the program's name and `samples_folder` the SFZ files'
// shared folder of samples. The macOS app's name is the program's name with a capital letter.
std::string HelpOf(const std::string& program, const std::string& samples_folder, const ConverterHelp& help);

// The help of `converter` (HelpOf above).
template <typename Perform, typename Source, typename Conversion>
std::string HelpOf(const Converter<Perform, Source, Conversion>& converter)
{
    return HelpOf(converter.program, converter.samples_folder, converter);
}

namespace detail
{

// The name and the version of a program for xsflib's ParseArguments, from a version line such as "xyz2midi 1.0.0".
struct ProgramVersion
{
    std::string name;
    std::string version;
};

ProgramVersion ProgramVersionOf(const std::string& version_line);

} // namespace detail

// Reads the command line `args`, in UTF-8 with the program's name first, into `options` with xsflib's ParseArguments.
// -h and --help print the help (HelpOf) to stdout, and --version the version line. An unknown option, a missing or
// bad value, -o with several inputs and options that `converter.check_options` refuses print an error and give exit
// code 2. Without inputs, the help goes to stderr, with exit code 2. Returns 0 to go on, -1 when there's nothing more
// to do (after --help or --version), or the exit code.
template <typename Perform, typename Source, typename Conversion>
int ReadOptions(const std::vector<std::string>& args, const Converter<Perform, Source, Conversion>& converter,
                Options<Perform>& options)
{
    // xsflib's parser reads the arguments of a main function.
    std::vector<std::string> arguments = args;
    std::vector<char*> argv;
    for (std::string& argument : arguments)
    {
        argv.push_back(argument.data());
    }

    argv.push_back(nullptr);

    const auto usage = [&converter](std::FILE* out)
    {
        std::fputs(HelpOf(converter).c_str(), out);
    };
    const auto option = [&converter, &options](const std::string& a, xsflib::cli::OptionValue& value)
    {
        OptionReader reader(a, value);
        try
        {
            return TakeOption(a, reader, options, converter.option) ? 0 : -1;
        }
        catch (const MissingValue&)
        {
            return 0; // ParseArguments reports the missing value
        }
        catch (const std::exception& e)
        {
            std::fprintf(stderr, "error: %s\n", e.what());
            return 2;
        }
    };

    const detail::ProgramVersion program = detail::ProgramVersionOf(converter.version_line);
    const int argc = static_cast<int>(arguments.size());
    if (const int parsed = xsflib::cli::ParseArguments(program, argc, argv.data(), usage, option, options.archives))
    {
        return parsed;
    }

    if (!options.output.empty())
    {
        if (const int several = xsflib::cli::RequireSingleInput(options.archives.size(), converter.input_word))
        {
            return several;
        }
    }

    if (converter.check_options)
    {
        try
        {
            converter.check_options(options);
        }
        catch (const std::exception& e)
        {
            std::fprintf(stderr, "error: %s\n", e.what());
            return 2;
        }
    }

    return 0;
}

// Processes the inputs named on the command line and returns the exit status (ReadOptions). `other`, if set, converts
// the inputs that another of the program's converters reads. An input that fails doesn't stop the rest. Its error is
// "error: <input>: <what>".
template <typename Perform, typename Source, typename Conversion>
int Run(const std::vector<std::string>& args, const Converter<Perform, Source, Conversion>& converter,
        const std::type_identity_t<OtherInput<Perform>>& other = {})
{
    Options<Perform> options;
    if (const int read = ReadOptions(args, converter, options))
    {
        return read < 0 ? 0 : read;
    }

    if (converter.before_inputs)
    {
        converter.before_inputs();
    }

    const std::regex only(options.only.empty() ? std::string(".*") : options.only);
    const bool several = options.archives.size() > 1;
    std::vector<std::pair<std::filesystem::path, std::string>> used_folders;
    int rc = 0;
    for (std::size_t i = 0; i < options.archives.size(); i++)
    {
        // Separate input reports with a blank line; the macOS app uses this to split them.
        if (i > 0 && (options.list || !options.quiet))
        {
            std::printf("\n");
        }

        // Continue with the remaining inputs after an error.
        const std::string& path = options.archives[i];
        try
        {
            const std::optional<int> other_rc =
                other ? other(path, options, only, several, used_folders) : std::nullopt;
            rc = std::max(rc,
                          other_rc ? *other_rc : ConvertInput(path, options, only, several, used_folders, converter));
        }
        catch (const std::exception& e)
        {
            std::fprintf(stderr, "error: %s: %s\n", Utf8(PathFromUtf8(path).filename()).c_str(), e.what());
            rc = 1;
        }
    }

    return rc;
}

} // namespace ntdlib::sequence_export
