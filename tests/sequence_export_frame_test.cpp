// SPDX-License-Identifier: MIT

// Tests of the command-line frame: the text and file helpers, the options with their messages and exit codes, and the
// batch with a converter made up here. The batch's files go in a temporary folder. Also the help of a converter of
// sound archives. MakeArchiveConverter's converters open both kinds of sound archive.

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "xsflib/cli/help.h"
#include "xsflib/cli/tool.h"
#include "xsflib/testing/capture.h"
#include "xsflib/testing/check.h"
#include "xsflib/testing/command_line.h"

#include "ntdlib/rsar/formats.h"
#include "ntdlib/sar/formats.h"
#include "ntdlib/sequence_export/archive_converter.h"
#include "ntdlib/sequence_export/consoles.h"
#include "ntdlib/sequence_export/frame.h"
#include "ntdlib/sequence_export/performance.h"
#include "ntdlib/sound_pieces.h"
#include "ntdlib/testing/rsar_files.h"
#include "ntdlib/testing/sar_files.h"
#include "temp_folder.h"

using namespace ntdlib::sequence_export;
using ntdlib::testing::TempFolder;
using xsflib::testing::Check;
using xsflib::testing::ErrorOf;
using xsflib::testing::OutputOf;

namespace fs = std::filesystem;

namespace
{

// A Conversion as the frame reads it.
struct FakePerformance
{
    bool loop = false;
    int loops = 0;
    bool holds = false;
    bool truncated = false;
    double seconds = 0;
    std::vector<int> presets;
    std::map<std::string, uint32_t> approximations;
};

struct FakeSfzFile
{
    std::string name;
    std::string text;
};

struct FakeSfzSample
{
    std::string name;
    std::vector<uint8_t> wav;
};

struct FakeSfz
{
    std::vector<FakeSfzFile> files;
    std::vector<FakeSfzSample> samples;
};

struct FakeConversion
{
    FakePerformance performance;
    std::vector<uint8_t> midi;
    std::vector<uint8_t> sf2;
    FakeSfz sfz;
    std::size_t samples = 0;
    int channels = 0;
    std::vector<std::string> warnings;
};

// An input of the made-up converter: a text file with a sequence name on each line.
struct FakeSource
{
    std::vector<std::string> names;
};

std::vector<uint8_t> Bytes(const std::string& s)
{
    return std::vector<uint8_t>(s.begin(), s.end());
}

std::string Text(const std::optional<std::vector<uint8_t>>& bytes)
{
    return bytes ? std::string(bytes->begin(), bytes->end()) : "<none>";
}

// The made-up converter. Its sequences convert to files that hold their names. A sequence named "bad" fails, and one
// named "alone" can't be converted from the input alone.
// `prepared_loops` and `before_inputs` record what the hooks received.
struct FakeConverter
{
    FakeConverter()
    {
        converter.program = "fake";
        converter.version_line = "fake 1.2.3";
        converter.input_word = "input";
        converter.folder_message = "a folder, not a list of names";
        converter.samples_folder = "samples";
        converter.description = {"fake converts the lines of a text file."};
        converter.option = VarOption<PerformOptions>;
        converter.before_inputs = [this]()
        {
            before_inputs++;
        };
        converter.open = [](const fs::path& input, const std::string&) -> std::optional<FakeSource>
        {
            const std::optional<std::vector<uint8_t>> bytes = ReadFile(input);
            if (!bytes)
            {
                return std::nullopt;
            }

            FakeSource source;
            std::string line;
            for (const uint8_t b : *bytes)
            {
                if (b == '\n')
                {
                    source.names.push_back(line);
                    line.clear();
                }
                else
                {
                    line.push_back(static_cast<char>(b));
                }
            }

            return source;
        };
        converter.sequences = [](const FakeSource& source)
        {
            std::vector<Sequence> sequences;
            for (std::size_t i = 0; i < source.names.size(); i++)
            {
                sequences.push_back({i, source.names[i]});
            }

            return sequences;
        };
        converter.prepare =
            [](const fs::path&, const FakeSource&, const Options<PerformOptions>&, PerformOptions& perform)
        {
            perform.loops += 10;
        };
        converter.convert = [this](FakeSource& source, std::size_t index, const PerformOptions& perform)
        {
            const std::string& name = source.names[index];
            if (name == "bad")
            {
                throw std::runtime_error("can't convert it");
            }
            if (name == "alone")
            {
                throw NotConverted("needs another input");
            }

            prepared_loops = perform.loops;
            FakeConversion c;
            if (name == "warned")
            {
                c.warnings.push_back("a warning");
            }
            c.midi = Bytes("MIDI " + name);
            c.sf2 = Bytes("SF2 " + name);
            c.sfz.files.push_back({"Track 0.sfz", "<region> sample=../samples/shared.wav"});
            c.sfz.samples.push_back({"shared.wav", Bytes("WAV")});

            return c;
        };
    }

    Converter<PerformOptions, FakeSource, FakeConversion> converter;
    int before_inputs = 0;
    int prepared_loops = 0;
};

// What ReadOptions gave for the made-up converter, with `extra` as its extra options, and the command line "fake"
// followed by `arguments`: the options, and what it returned and printed.
struct Read
{
    Options<PerformOptions> options;
    xsflib::testing::Printed printed;
};

Read ReadArguments(const std::vector<std::string>& arguments, const OptionHandler<PerformOptions>& extra,
                   const std::function<void(const Options<PerformOptions>&)>& check_options = {})
{
    const TempFolder folder("sequence_export_frame_test");
    FakeConverter fake;
    fake.converter.option = extra;
    fake.converter.check_options = check_options;
    std::vector<std::string> args = {"fake"};
    args.insert(args.end(), arguments.begin(), arguments.end());
    Read read;
    const auto call = [&]
    {
        return ReadOptions(args, fake.converter, read.options);
    };

    read.printed = xsflib::testing::Capture(folder.Path(), call);

    return read;
}

// The exit code and the stderr of ReadArguments, such as "2 error: unknown option --bad (see --help)\n".
std::string ErrorOfArguments(const std::vector<std::string>& arguments, const OptionHandler<PerformOptions>& extra)
{
    const Read read = ReadArguments(arguments, extra);

    return std::to_string(read.printed.result) + " " + read.printed.err;
}

void TestText()
{
    const std::string kName = "caf\xc3\xa9/\xc3\xbc.mid";

    const fs::path path = PathFromUtf8(kName);

    Check(Utf8(path) == kName, "a UTF-8 path survives the round trip");
    XSFLIB_CHECK(AsciiLower("AbC \xc3\x89") == "abc \xc3\x89");
    XSFLIB_CHECK(Duration(65.3) == "1:05.3");
    XSFLIB_CHECK(Duration(59.96) == "1:00.0");
    XSFLIB_CHECK(Duration(0) == "0:00.0");
    XSFLIB_CHECK(ParseInteger("42") == 42);
    XSFLIB_CHECK(ParseInteger("-7") == -7);
    XSFLIB_CHECK(ParseInteger("0x1F") == 31);
    XSFLIB_CHECK(ParseInteger("-0x10") == -16);
    XSFLIB_CHECK(!ParseInteger(""));
    XSFLIB_CHECK(!ParseInteger("x"));
    XSFLIB_CHECK(!ParseInteger("4294967296"));
}

// An input's output folders take distinct names, without regard to case, after the names already taken.
void TestUniqueFolders()
{
    std::set<std::string> folders = {"samples"};

    const std::string first = UniqueFolder("BGM", folders);
    const std::string second = UniqueFolder("bgm", folders);
    const std::string third = UniqueFolder("BGM", folders);
    const std::string samples = UniqueFolder("Samples", folders);

    XSFLIB_CHECK(first == "BGM");
    XSFLIB_CHECK(second == "bgm_2");
    XSFLIB_CHECK(third == "BGM_3");
    XSFLIB_CHECK(samples == "Samples_2");
    XSFLIB_CHECK(folders == std::set<std::string>({"bgm", "bgm_2", "bgm_3", "samples", "samples_2"}));
}

void TestFiles()
{
    const TempFolder folder("sequence_export_frame_test");
    const fs::path file = folder.Path() / "a.bin";
    const fs::path nowhere = folder.Path() / "missing" / "b.bin";

    WriteFile(file, std::string("hello"));
    const std::string error = ErrorOf([&]() { WriteFile(nowhere, std::string("x")); });

    Check(Text(ReadFile(file)) == "hello", "a file reads back what was written");
    Check(!ReadFile(nowhere), "a missing file reads as nothing");
    Check(error == "can't write " + Utf8(nowhere), "a failed write names the file: " + error);
}

void TestGroupFilesInSarcs()
{
    // An archive with two groups kept outside it. Group A holds its bank A, file 1, and group B its bank B, file 2.
    namespace sar_files = ntdlib::testing::sar_files;
    sar_files::ArchiveSpec spec;
    spec.sounds = {{.name = "SEQ", .file = 0, .banks = {0, 1}}};
    spec.banks = {{"BANK_A", 1}, {"BANK_B", 2}};
    spec.players = {{"PLAYER", 1}};
    spec.groups = {{"GROUP_A", 0xFFFFFFFF}, {"GROUP_B", 0xFFFFFFFF}};
    spec.files = {{sar_files::Sequence(true, {0xff}, {}), "", false}, {{}, "", true}, {{}, "", true}};
    const TempFolder folder("sequence_export_frame_test");
    const fs::path input = folder.Write("Sound.bfsar", sar_files::Archive(true, spec));
    const auto load = [&input]
    {
        return ntdlib::sar::SoundArchive::Load(*ReadFile(input), CafeSettings().archive);
    };
    const auto bank = [](const std::string& text)
    {
        return Bytes("FBNK " + text);
    };
    const auto text = [](std::span<const uint8_t> data)
    {
        return std::string(data.begin(), data.end());
    };

    // A SARC with another archive's group. Its file 1 is a wave archive. No group is found.
    folder.Write("A.sarc", sar_files::Sarc(
                               true, {sar_files::Group(true, {{1, Bytes("FWAR")}, {2, bank("of another archive")}})}));
    ntdlib::sar::SoundArchive alone = load();
    Check(AddGroupFiles(alone, input, "Sound.bfsar") == 0 && alone.FileData(1).empty() && alone.FileData(2).empty(),
          "another archive's group in a SARC is left out");

    // Group A's file beside the archive, and a SARC with copies of both groups. Group B comes from the SARC. The SARC's
    // copy of group A changes nothing. Only the file found by its name keeps its group.
    folder.Write("GROUP_A.bfgrp", sar_files::Group(true, {{1, bank("A by name")}}));
    folder.Write("B.sarc", sar_files::Sarc(true, {sar_files::Group(true, {{1, bank("A in a SARC")}}),
                                                  sar_files::Group(true, {{2, bank("B in a SARC")}})}));
    ntdlib::sar::SoundArchive both = load();
    Check(AddGroupFiles(both, input, "Sound.bfsar") == 3 && text(both.FileData(1)) == "FBNK A by name" &&
              text(both.FileData(2)) == "FBNK B in a SARC" &&
              both.GroupFileGroups() == std::vector<std::string>{"GROUP_A", "", ""},
          "a group in a SARC after the groups found by name");

    // With every group found by name, the SARCs aren't read.
    folder.Write("GROUP_B.bfgrp", sar_files::Group(true, {{2, bank("B by name")}}));
    ntdlib::sar::SoundArchive named = load();
    Check(AddGroupFiles(named, input, "Sound.bfsar") == 2 && text(named.FileData(2)) == "FBNK B by name" &&
              named.GroupFileGroups() == std::vector<std::string>{"GROUP_A", "GROUP_B"},
          "no SARC read once every group is found");
}

void TestGroupFilesOfThe3ds()
{
    // A 3DS archive with a group kept outside it. The group holds the archive's bank, file 1. A file of the group under
    // the Wii U's name isn't taken. The 3DS's name is.
    namespace sar_files = ntdlib::testing::sar_files;
    constexpr ntdlib::sar::Flavor kCtr = ntdlib::sar::Flavor::kCtr;
    sar_files::ArchiveSpec spec;
    spec.sounds = {{.name = "SEQ", .file = 0, .banks = {0}}};
    spec.banks = {{"BANK_A", 1}};
    spec.players = {{"PLAYER", 1}};
    spec.groups = {{"GROUP_A", 0xFFFFFFFF}};
    spec.files = {{sar_files::Sequence(kCtr, {0xff}, {}), "", false}, {{}, "", true}};
    const TempFolder folder("sequence_export_frame_test");
    const fs::path input = folder.Write("Sound.bcsar", sar_files::Archive(kCtr, spec));
    const auto load = [&input]
    {
        ntdlib::sar::Options options;
        options.flavor = kCtr;
        return ntdlib::sar::SoundArchive::Load(*ReadFile(input), options);
    };

    folder.Write("GROUP_A.bfgrp", sar_files::Group(kCtr, {{1, Bytes("CBNK under the Wii U's name")}}));
    ntdlib::sar::SoundArchive other = load();
    Check(AddGroupFiles(other, input, "Sound.bcsar") == 0 && other.FileData(1).empty(),
          "a 3DS group's file under the Wii U's name is left out");

    folder.Write("GROUP_A.bcgrp", sar_files::Group(kCtr, {{1, Bytes("CBNK A by name")}}));
    ntdlib::sar::SoundArchive named = load();
    Check(AddGroupFiles(named, input, "Sound.bcsar") == 1 &&
              std::string(named.FileData(1).begin(), named.FileData(1).end()) == "CBNK A by name" &&
              named.GroupFileGroups() == std::vector<std::string>{"GROUP_A"},
          "a 3DS group's file is found as <group>.bcgrp, and keeps its group");
}

void TestOptions()
{
    const OptionHandler<PerformOptions> var = VarOption<PerformOptions>;

    const Read o = ReadArguments({"--output", "out", "--only", "BGM", "--loops", "0", "--seed", "0x10", "--var", "3=-5",
                                  "--list", "-q", "a.bin"},
                                 var);
    const Read help = ReadArguments({"-h", "--bad"}, var);
    const Read version = ReadArguments({"--version"}, var);
    const Read none = ReadArguments({}, var);

    XSFLIB_CHECK(o.printed.result == 0 && o.printed.out.empty() && o.printed.err.empty());
    XSFLIB_CHECK(o.options.output == "out" && o.options.only == "BGM" && o.options.list && o.options.quiet);
    XSFLIB_CHECK(o.options.perform.loops == 1 && o.options.perform.seed == 16 && o.options.seed == 16u);
    XSFLIB_CHECK(o.options.perform.variables.size() == 1 && o.options.perform.variables.at(3) == -5);
    XSFLIB_CHECK(o.options.archives == std::vector<std::string>{"a.bin"});
    XSFLIB_CHECK(!ReadArguments({"a.bin"}, var).options.seed);
    Check(help.printed.result == -1 && help.printed.out.starts_with("usage: fake [options] <input> [<input> ...]\n") &&
              help.printed.err.empty(),
          "-h prints the help to stdout and stops before the next option: " + help.printed.err);
    Check(version.printed.result == -1 && version.printed.out == "fake 1.2.3\n", "--version: " + version.printed.out);
    Check(none.printed.result == 2 && none.printed.out.empty() && none.printed.err.starts_with("usage: fake "),
          "without inputs, the help goes to stderr with exit code 2");

    // A bad command line gives exit code 2 and one error line.
    auto error = [&](const std::vector<std::string>& args)
    {
        return ErrorOfArguments(args, var);
    };
    XSFLIB_CHECK(error({"--bad", "a.bin"}) == "2 error: unknown option --bad (see --help)\n");
    XSFLIB_CHECK(error({"--loops"}) == "2 error: --loops requires a value\n");
    XSFLIB_CHECK(error({"--var"}) == "2 error: --var requires a value\n");
    XSFLIB_CHECK(error({"--loops", "two", "a.bin"}) == "2 error: --loops requires a number, not two\n");
    XSFLIB_CHECK(error({"--seed", "0x100000000", "a.bin"}) == "2 error: --seed 0x100000000 is out of range\n");
    XSFLIB_CHECK(error({"--seed", "-5", "a.bin"}) == "2 error: --seed requires a number, not -5\n");
    XSFLIB_CHECK(error({"--seed", "99999999999x"}) == "2 error: --seed requires a number, not 99999999999x\n");
    XSFLIB_CHECK(error({"--loops", "4294967296"}) == "2 error: --loops 4294967296 is out of range\n");
    XSFLIB_CHECK(error({"--var", "3"}) == "2 error: --var requires N=V, not 3\n");
    XSFLIB_CHECK(error({"--var", "32=1"}) == "2 error: --var 32=1 is out of range\n");
    XSFLIB_CHECK(error({"--var", "1=32768"}) == "2 error: --var 1=32768 is out of range\n");
    XSFLIB_CHECK(error({"-o", "out", "a.bin", "b.bin"}) == "2 error: -o requires a single input\n");

    // A pattern that isn't a regular expression is a bad value. The reason comes from the C++ library: its text
    // differs between libraries, but it starts in lower case and has no final period.
    const std::string bad_pattern = error({"--only", "(", "a.bin"});
    const std::string kPatternError = "2 error: --only: not a valid regular expression (";
    const char first = bad_pattern.size() > kPatternError.size() ? bad_pattern[kPatternError.size()] : '\0';
    Check(bad_pattern.starts_with(kPatternError) && bad_pattern.ends_with(")\n") && first == AsciiLower(first) &&
              !bad_pattern.ends_with(".)\n"),
          "a bad --only pattern: " + bad_pattern);
    XSFLIB_CHECK(ErrorOfArguments({"--var", "1=2", "a.bin"}, {}) == "2 error: unknown option --var (see --help)\n");
}

// check_options gets the options once the command line is read. An error that it throws gives exit code 2.
void TestCheckOptions()
{
    std::vector<std::string> checked;
    const auto keep = [&checked](const Options<PerformOptions>& options)
    {
        checked = options.archives;
    };
    const auto refuse = [](const Options<PerformOptions>&)
    {
        throw std::runtime_error("--list and --loops don't go together");
    };

    const Read kept = ReadArguments({"a.bin"}, {}, keep);
    const Read refused = ReadArguments({"a.bin"}, {}, refuse);

    XSFLIB_CHECK(kept.printed.result == 0 && checked == std::vector<std::string>{"a.bin"});
    XSFLIB_CHECK(refused.printed.result == 2 && refused.printed.err == "error: --list and --loops don't go together\n");
}

void TestVoicesOption()
{
    // --voices takes a count of voices from 1 to 1024, or off as 0. Without it, voice_limit is 0: every note is kept.
    const OptionHandler<PerformOptions> voices = VoicesOption<PerformOptions>;
    auto parse = [&](const std::string& value)
    {
        return ReadArguments({"--voices", value, "a.bin"}, voices).options.perform.voice_limit;
    };
    auto error = [&](const std::string& value)
    {
        return ErrorOfArguments({"--voices", value, "a.bin"}, voices);
    };

    XSFLIB_CHECK(parse("78") == 78 && parse("0x60") == 96 && parse("1024") == 1024);
    XSFLIB_CHECK(parse("off") == 0);
    XSFLIB_CHECK(ReadArguments({"a.bin"}, voices).options.perform.voice_limit == 0);
    XSFLIB_CHECK(error("0") == "2 error: --voices 0 is out of range\n");
    XSFLIB_CHECK(error("1025") == "2 error: --voices 1025 is out of range\n");
    XSFLIB_CHECK(error("all") == "2 error: --voices requires a number or off, not all\n");
}

// --fix-driver-bugs sets the known bugs to their fixes, for options with a member known_bugs. By default the bugs
// follow the mode, which a conversion resolves as the console's: every bug plays. Options without the member take the
// option and change nothing.
void TestFixDriverBugs()
{
    struct NoKnownBugs
    {
        int loops = 1;
        uint32_t seed = 0;
    };

    const Read fixed = ReadArguments({"--fix-driver-bugs", "a.bin"}, {});
    const Read plain = ReadArguments({"a.bin"}, {});
    xsflib::testing::CommandLine line("fake", {"--fix-driver-bugs"});
    int i = 1;
    xsflib::cli::OptionValue value(line.Argc(), line.Argv(), i);
    OptionReader reader("--fix-driver-bugs", value);
    Options<NoKnownBugs> other;
    const bool taken = TakeOption<NoKnownBugs>("--fix-driver-bugs", reader, other, {});

    XSFLIB_CHECK(fixed.options.perform.known_bugs == xsflib::KnownBugSetting::kFix);
    XSFLIB_CHECK(fixed.options.archives == std::vector<std::string>{"a.bin"});
    XSFLIB_CHECK(plain.options.perform.known_bugs == xsflib::KnownBugSetting::kFollowMode);
    XSFLIB_CHECK(xsflib::KnownBugs(plain.options.perform.known_bugs, false) == xsflib::KnownBugs());
    XSFLIB_CHECK(taken && other.perform.loops == 1);
}

// OptionsWithPerform gives another converter's options the frame's options, and the options to play a sequence that
// both have. --seed carries over only when the command line gives it.
void TestOptionsWithPerform()
{
    struct OtherPerform
    {
        int loops = 1;
        uint32_t seed = 0;
        int voice_limit = 0;
        int ports = 7;
    };

    const OptionHandler<PerformOptions> voices = VoicesOption<PerformOptions>;
    const Read given =
        ReadArguments({"--loops", "3", "--seed", "5", "--voices", "8", "--list", "-o", "out", "a.bin"}, voices);
    const Read plain = ReadArguments({"a.bin"}, voices);

    const Options<OtherPerform> converted = OptionsWithPerform<OtherPerform>(given.options);
    const Options<OtherPerform> defaults = OptionsWithPerform<OtherPerform>(plain.options);

    XSFLIB_CHECK(converted.archives == std::vector<std::string>{"a.bin"} && converted.output == "out" &&
                 converted.list);
    XSFLIB_CHECK(converted.perform.loops == 3 && converted.perform.seed == 5 && converted.perform.voice_limit == 8);
    XSFLIB_CHECK(converted.perform.ports == 7);
    XSFLIB_CHECK(plain.options.perform.seed == 0x12345678 && defaults.perform.seed == 0 && !defaults.seed);
}

void TestFixedBugs()
{
    constexpr xsflib::KnownBug kWrap{.id = "xyz-wrap", .console = "XYZ", .driver = "XYZ", .description = "A wrap."};
    constexpr xsflib::KnownBug kClick{.id = "xyz-click", .console = "XYZ", .driver = "XYZ", .description = "A click."};
    Performance performance;

    performance.AddFixedBug(kWrap);
    performance.AddFixedBug(kClick);
    performance.AddFixedBug(kWrap);

    XSFLIB_CHECK(performance.fixed_bugs.size() == 2);
    XSFLIB_CHECK(performance.fixed_bugs[0].id == "xyz-wrap" && performance.fixed_bugs[1].id == "xyz-click");
}

void TestArchiveOptions()
{
    // --voices is an option only where the console has a voice count. The program's options still follow.
    ArchiveConverter<ntdlib::sar::SoundArchive> c;
    const OptionHandler<PerformOptions> options = ArchiveOptions(c);
    const std::vector<std::string> kArgs = {"--voices", "78", "--var", "1=2", "a.bin"};

    const std::string unknown = ErrorOfArguments(kArgs, options);
    c.settings.voice_limit = 96;
    const Read o = ReadArguments(kArgs, options);

    XSFLIB_CHECK(unknown == "2 error: unknown option --voices (see --help)\n");
    XSFLIB_CHECK(o.options.perform.voice_limit == 78 && o.options.perform.variables.at(1) == 2);
}

void TestSwitchHasNoVoices()
{
    // The Switch's model doesn't drop the notes that nn::atk drops. A program for the Switch offers no --voices.
    ArchiveConverter<ntdlib::sar::SoundArchive> c;
    c.settings = SwitchSettings();

    const std::string text = UsageText(c);

    XSFLIB_CHECK(c.settings.voice_limit == 0);
    XSFLIB_CHECK(text.find("--voices") == std::string::npos);
}

void TestBatch()
{
    const TempFolder folder("sequence_export_frame_test");
    const fs::path input = folder.Path() / "game.txt";
    WriteFile(input, std::string("Song\nsong\nsamples\nbad\n"));
    FakeConverter fake;
    const fs::path out = folder.Path() / "game_fake";

    const int rc = Run({"fake", "--quiet", "--loops", "2", Utf8(input)}, fake.converter);

    Check(rc == 1, "a sequence that fails makes the exit status 1");
    Check(Text(ReadFile(out / "Song.mid")) == "MIDI Song", "a sequence's MIDI file goes in <input>_<program>");
    Check(Text(ReadFile(out / "song_1.mid")) == "MIDI song", "a name that differs only in case gets its index");
    Check(Text(ReadFile(out / "samples_2.sf2")) == "SF2 samples", "the samples folder's name is taken");
    Check(Text(ReadFile(out / "sfz" / "Song" / "Track 0.sfz")).starts_with("<region>"), "the SFZ files go in sfz");
    Check(Text(ReadFile(out / "sfz" / "samples" / "shared.wav")) == "WAV", "the shared samples go in sfz/samples");
    Check(!fs::exists(out / "bad.mid"), "a sequence that fails writes nothing");
    Check(fake.before_inputs == 1 && fake.prepared_loops == 12, "the hooks run, and prepare sets the options");
}

void TestNotConverted()
{
    // A sequence that the input alone can't convert is listed, and the run still succeeds.
    const TempFolder folder("sequence_export_frame_test");
    const fs::path input = folder.Path() / "game.txt";
    WriteFile(input, std::string("Song\nalone\n"));
    FakeConverter fake;
    const fs::path out = folder.Path() / "game_fake";

    const int rc = Run({"fake", "--quiet", Utf8(input)}, fake.converter);

    Check(rc == 0, "a sequence that isn't converted leaves the exit status 0");
    Check(Text(ReadFile(out / "Song.mid")) == "MIDI Song", "the other sequences convert");
    Check(!fs::exists(out / "alone.mid"), "a sequence that isn't converted writes nothing");
}

void TestSequenceMessages()
{
    // The lines of a sequence with a warning, one that fails and one that isn't converted, with and without --quiet.
    const TempFolder folder("sequence_export_frame_test");
    const fs::path input = folder.Path() / "game.txt";
    WriteFile(input, std::string("warned\nbad\nalone\n"));
    FakeConverter fake;
    const auto run = [&folder, &fake](const std::vector<std::string>& args)
    {
        const auto call = [&args, &fake]
        {
            return Run(args, fake.converter);
        };

        return xsflib::testing::Capture(folder.Path(), call);
    };

    const xsflib::testing::Printed quiet = run({"fake", "--quiet", "-o", Utf8(folder.Path() / "quiet"), Utf8(input)});
    const xsflib::testing::Printed loud = run({"fake", "-o", Utf8(folder.Path() / "loud"), Utf8(input)});

    const std::string failed = "error: bad: can't convert it\n";
    const std::string alone = "warning: alone: not converted: needs another input\n";
    Check(quiet.result == 1 && loud.result == 1, "the sequence that fails makes the exit status 1");
    Check(quiet.out.empty(), "--quiet prints nothing on stdout");
    Check(quiet.err == "warning: warned: a warning\n" + failed + alone,
          "--quiet prints a sequence's warning, the failure and the sequence that isn't converted on stderr");
    Check(loud.out.find("      warning: a warning\n") != std::string::npos,
          "without --quiet, a sequence's warning goes under its line on stdout");
    Check(loud.err == failed + alone, "without --quiet, stderr has the failure and the sequence that isn't converted");
}

void TestBatchInputs()
{
    const TempFolder folder("sequence_export_frame_test");
    const fs::path a = folder.Path() / "x.a";
    const fs::path b = folder.Path() / "x.b";
    WriteFile(a, std::string("One\n"));
    WriteFile(b, std::string("Two\n"));
    FakeConverter fake;

    const auto run = [&folder, &fake](const std::vector<std::string>& args)
    {
        const auto call = [&args, &fake]
        {
            return Run(args, fake.converter);
        };

        return xsflib::testing::Capture(folder.Path() / "x.a.messages", call);
    };
    fs::create_directories(folder.Path() / "x.a.messages");
    const std::string none_path = Utf8(folder.Path() / "none");

    const int collision = Run({"fake", "--quiet", Utf8(a), Utf8(b)}, fake.converter);
    const xsflib::testing::Printed missing = run({"fake", "--quiet", none_path});
    const xsflib::testing::Printed is_folder = run({"fake", "--quiet", Utf8(folder.Path() / "x.a.messages")});
    const xsflib::testing::Printed listed = run({"fake", "--list", "--only", "^T", Utf8(b)});
    const xsflib::testing::Printed none = run({"fake", "--quiet", "--only", "^Z", Utf8(b)});
    const xsflib::testing::Printed several = run({"fake", "-o", "out", Utf8(a), Utf8(b)});

    Check(collision == 1, "an input whose output folder another input took fails");
    Check(Text(ReadFile(folder.Path() / "x_fake" / "One.mid")) == "MIDI One", "the first input still converts");
    Check(!fs::exists(folder.Path() / "x_fake" / "Two.mid"), "the second input writes nothing");
    Check(missing.result == 1 && missing.err == "error: " + none_path + ": can't read it\n",
          "an input that can't be read: " + missing.err);
    Check(is_folder.result == 1 &&
              is_folder.err == "error: " + Utf8(folder.Path() / "x.a.messages") + ": a folder, not a list of names\n",
          "a folder that the converter doesn't read: " + is_folder.err);
    Check(listed.result == 0 && listed.out == "Two\n" && listed.err.empty(), "--list prints to stdout: " + listed.out);
    Check(none.result == 1 && none.err == "error: x.b: no sequences match\n", "--only matches nothing: " + none.err);
    Check(several.result == 2 && several.err == "error: -o requires a single input\n",
          "-o with several inputs: " + several.err);
    Check(Run({"fake", "--version"}, fake.converter) == 0 && Run({"fake"}, fake.converter) == 2, "--version and usage");
    Check(fake.before_inputs == 5, "the hook runs for each run with inputs, after the options are checked");
}

void TestFolderInputs()
{
    // A program that reads folders gets them as inputs. A folder's output goes beside it, with or without a separator,
    // "." or ".." at the end of its path.
    const TempFolder folder("sequence_export_frame_test");
    const fs::path set = folder.Path() / "set";
    fs::create_directories(set / "sub");
    WriteFile(set / "names.txt", std::string("One\n"));
    FakeConverter fake;
    fake.converter.reads_folders = true;
    const auto open = fake.converter.open;
    fake.converter.open = [open](const fs::path& input, const std::string& name)
    {
        return open(input / "names.txt", name);
    };

    const int separator = Run({"fake", "--quiet", Utf8(set) + "/"}, fake.converter);
    const bool beside = fs::exists(folder.Path() / "set_fake" / "One.mid") && !fs::exists(set / "_fake");
    fs::remove_all(folder.Path() / "set_fake");
    const int dot = Run({"fake", "--quiet", Utf8(set) + "/."}, fake.converter);
    const bool dot_beside = fs::exists(folder.Path() / "set_fake" / "One.mid") && !fs::exists(set / "._fake");
    fs::remove_all(folder.Path() / "set_fake");
    const int dot_separator = Run({"fake", "--quiet", Utf8(set) + "/./"}, fake.converter);
    const bool dot_separator_beside = fs::exists(folder.Path() / "set_fake" / "One.mid") && !fs::exists(set / "._fake");
    fs::remove_all(folder.Path() / "set_fake");
    const int parent = Run({"fake", "--quiet", Utf8(set / "sub") + "/.."}, fake.converter);
    const bool parent_beside =
        fs::exists(folder.Path() / "set_fake" / "One.mid") && !fs::exists(set / "sub" / ".._fake");
    fs::remove_all(folder.Path() / "set_fake");
    const int plain = Run({"fake", "--quiet", Utf8(set)}, fake.converter);

    Check(plain == 0 && Text(ReadFile(folder.Path() / "set_fake" / "One.mid")) == "MIDI One", "a folder converts");
    Check(separator == 0 && beside, "a folder's path that ends in a separator");
    Check(dot == 0 && dot_beside, "a folder's path that ends in .");
    Check(dot_separator == 0 && dot_separator_beside, "a folder's path that ends in . and a separator");
    Check(parent == 0 && parent_beside, "a folder's path that ends in ..");
}

void TestFolderInputThroughALink()
{
    // For "linked/link/..", where link is a symbolic link to real/inner, the frame reads the folder that the system
    // opens and writes its output beside it (R-A97). macOS resolves the ".." from the link's target and opens real.
    // Windows removes "link/.." from the path and opens linked.
    const TempFolder folder("sequence_export_frame_test");
    const fs::path real = folder.Path() / "real";
    const fs::path linked = folder.Path() / "linked";
    fs::create_directories(real / "inner");
    fs::create_directories(linked);
    WriteFile(real / "names.txt", std::string("Real\n"));
    WriteFile(linked / "names.txt", std::string("Linked\n"));
    std::error_code error;
    fs::create_directory_symlink(real / "inner", linked / "link", error);
    if (error)
    {
        // Windows makes symbolic links only with Developer Mode or as an administrator.
        std::printf("frame: can't make a symbolic link (%s). The check of a path through one is skipped.\n",
                    error.message().c_str());
        return;
    }
    FakeConverter fake;
    fake.converter.reads_folders = true;
    const auto open = fake.converter.open;
    fake.converter.open = [open](const fs::path& input, const std::string& name)
    {
        return open(input / "names.txt", name);
    };

    const bool target_side = Text(ReadFile(linked / "link" / ".." / "names.txt")) == "Real\n";
    const std::string opened = target_side ? "real" : "linked";
    const std::string other = target_side ? "linked" : "real";
    const std::string sequence = target_side ? "Real" : "Linked";

    const int result = Run({"fake", "--quiet", Utf8(linked / "link") + "/.."}, fake.converter);

    Check(result == 0 && Text(ReadFile(folder.Path() / (opened + "_fake") / (sequence + ".mid"))) == "MIDI " + sequence,
          "a folder's path that ends in .. after a symbolic link names the folder that the system opens, " + opened);
    Check(!fs::exists(folder.Path() / (other + "_fake")), "the other folder gets no output");
}

void TestOnlyPicksAPieceByItsLabels()
{
    // A piece of several sequences answers --only to its name and to the label of each of its sequences.
    const TempFolder folder("sequence_export_frame_test");
    const fs::path input = folder.Path() / "game.txt";
    WriteFile(input, std::string("Piece\nOther\n"));
    FakeConverter fake;
    fake.converter.sequences = [](const FakeSource& source)
    {
        return std::vector<Sequence>{{0, source.names[0], {"PIECE_S1", "PIECE_S2"}}, {1, source.names[1]}};
    };
    const fs::path out = folder.Path() / "game_fake";

    const int label = Run({"fake", "--quiet", "--only", "_S2$", Utf8(input)}, fake.converter);
    const int none = Run({"fake", "--quiet", "--only", "_S3$", Utf8(input)}, fake.converter);

    Check(label == 0 && fs::exists(out / "Piece.mid") && !fs::exists(out / "Other.mid"), "--only picks a label");
    Check(none == 1, "--only that picks no name and no label");
}

// A stand-in for a sound archive: the sounds that ArchiveSequences reads.
struct FakeArchive
{
    std::vector<ntdlib::sar::SoundInfo> sounds;

    const std::vector<ntdlib::sar::SoundInfo>& Sounds() const
    {
        return sounds;
    }
};

void TestArchiveSequencesWithPieces()
{
    // A piece of sounds 1 and 3 takes sound 1's place with its name and its labels. Sound 3 leaves the list. Sound 2 is
    // a stream.
    FakeArchive archive;
    for (const char* name : {"FIRST", "PIECE_A", "STREAM", "PIECE_B", "LAST"})
    {
        ntdlib::sar::SoundInfo sound;
        sound.name = name;
        sound.type =
            std::string_view(name) == "STREAM" ? ntdlib::sar::SoundType::kStream : ntdlib::sar::SoundType::kSequence;
        archive.sounds.push_back(sound);
    }
    const std::vector<ntdlib::SoundPiece> pieces = {{"PIECE", {1, 3}}};

    const std::vector<Sequence> sequences = ArchiveSequences(archive, pieces);

    Check(sequences.size() == 3, "a piece's later sequence leaves the list");
    Check(sequences.size() == 3 && sequences[0].index == 0 && sequences[0].labels.empty() && sequences[2].index == 4,
          "the other sequences stay as they are");
    Check(sequences.size() == 3 && sequences[1].index == 1 && sequences[1].name == "PIECE" &&
              sequences[1].labels == std::vector<std::string>{"PIECE_A", "PIECE_B"},
          "a piece takes its first sequence's place, with its name and labels");
}

void TestMegaMan9PiecesInAnRsar()
{
    // Mega Man 9's table of pieces (main.dol 0x802805c0) gives each piece's four sounds as one name followed by _S1,
    // _S2, _TR and _NO. In an RSAR, the four make a piece with the name, at the place of the first sound. Three of the
    // four make no piece. A stream with the first label doesn't start one. Neither does a label that is only the first
    // suffix.
    const ntdlib::rsar::SoundArchive archive =
        ntdlib::rsar::SoundArchive::Load(ntdlib::testing::rsar_files::MakeSoundTable({{"SEQ_TITLE_S1", 1, 0},
                                                                                      {"SEQ_TITLE_S2", 1, 0},
                                                                                      {"SEQ_TITLE_TR", 1, 0},
                                                                                      {"SEQ_TITLE_NO", 1, 0},
                                                                                      {"SEQ_JINGLE", 1, 0},
                                                                                      {"SEQ_SHORT_S1", 1, 0},
                                                                                      {"SEQ_SHORT_S2", 1, 0},
                                                                                      {"SEQ_SHORT_TR", 1, 0},
                                                                                      {"STRM_S1", 2, 0},
                                                                                      {"STRM_S2", 1, 0},
                                                                                      {"STRM_TR", 1, 0},
                                                                                      {"STRM_NO", 1, 0},
                                                                                      {"_S1", 1, 0}},
                                                                                     {"PLAYER_BGM"}));

    const std::vector<ntdlib::SoundPiece> pieces = ntdlib::FindSoundPieces(archive, ntdlib::kMegaMan9Channels);
    const std::vector<Sequence> sequences = ArchiveSequences(archive, std::span<const ntdlib::SoundPiece>(pieces));

    std::vector<std::string> names;
    for (const Sequence& sequence : sequences)
    {
        names.push_back(sequence.name);
    }

    const std::vector<std::string> kNames = {"SEQ_TITLE", "SEQ_JINGLE", "SEQ_SHORT_S1", "SEQ_SHORT_S2", "SEQ_SHORT_TR",
                                             "STRM_S2",   "STRM_TR",    "STRM_NO",      "_S1"};
    const std::vector<std::string> kLabels = {"SEQ_TITLE_S1", "SEQ_TITLE_S2", "SEQ_TITLE_TR", "SEQ_TITLE_NO"};
    Check(pieces.size() == 1 && pieces[0].name == "SEQ_TITLE" && pieces[0].sounds == std::vector<uint32_t>{0, 1, 2, 3},
          "the four labels of Mega Man 9 make one piece");
    Check(names == kNames && sequences[0].index == 0 && sequences[0].labels == kLabels && sequences[1].labels.empty(),
          "the piece takes its first sequence's place, with the four labels");
    Check(ntdlib::PieceStartingAt(pieces, 0) && !ntdlib::PieceStartingAt(pieces, 1), "the piece starts at sound 0");
}

void TestArchiveConverters()
{
    // MakeArchiveConverter makes a converter for each kind of sound archive. It opens an archive and lists its
    // sequences. A file that can't be read opens nothing.
    namespace rsar_files = ntdlib::testing::rsar_files;
    namespace sar_files = ntdlib::testing::sar_files;
    constexpr ntdlib::sar::Flavor kCtr = ntdlib::sar::Flavor::kCtr;
    const TempFolder folder("sequence_export_frame_test");

    sar_files::ArchiveSpec spec;
    spec.sounds = {{.name = "SEQ", .file = 0, .player = 0}};
    spec.players = {{"PLAYER", 1}};
    spec.files = {{sar_files::Sequence(kCtr, {0xFF}, {}), "", false}};
    ArchiveConverter<ntdlib::sar::SoundArchive> sar_converter;
    sar_converter.settings = CtrSettings();
    const Converter<PerformOptions, ntdlib::sar::SoundArchive, Conversion> sar = MakeArchiveConverter(sar_converter);
    const std::optional<ntdlib::sar::SoundArchive> sar_archive =
        sar.open(folder.Write("Sound.bcsar", sar_files::Archive(kCtr, spec)), "Sound.bcsar");

    Check(sar.input_word == "archive" && sar_archive && sar.sequences(*sar_archive).size() == 1 &&
              sar.sequences(*sar_archive)[0].name == "SEQ",
          "a converter of CSAR, FSAR and BFSAR archives lists their sequences");
    Check(!sar.open(folder.Path() / "missing.bcsar", "missing.bcsar"), "a missing CSAR archive opens nothing");
    Check(sar.folder_message == "a folder, not a sound archive", "the error for a folder: " + sar.folder_message);

    ArchiveConverter<ntdlib::rsar::SoundArchive> rsar_converter;
    const Converter<PerformOptions, ntdlib::rsar::SoundArchive, Conversion> rsar = MakeArchiveConverter(rsar_converter);
    const std::optional<ntdlib::rsar::SoundArchive> rsar_archive =
        rsar.open(folder.Write("Sound.brsar",
                               rsar_files::MakeSoundTable({{"SEQ_FIELD", 1, 0}, {"STRM_TITLE", 2, 0}}, {"PLAYER_BGM"})),
                  "Sound.brsar");

    Check(rsar_archive && rsar.sequences(*rsar_archive).size() == 1 &&
              rsar.sequences(*rsar_archive)[0].name == "SEQ_FIELD",
          "a converter of RSAR archives lists their sequences");
    Check(!rsar.open(folder.Path() / "missing.brsar", "missing.brsar"), "a missing RSAR archive opens nothing");
}

void TestOtherInputs()
{
    // An input that another of the program's converters reads doesn't reach the converter. Its status counts.
    const TempFolder folder("sequence_export_frame_test");
    const fs::path a = folder.Path() / "x.a";
    const fs::path b = folder.Path() / "y.other";
    WriteFile(a, std::string("One\n"));
    WriteFile(b, std::string("Two\n"));
    FakeConverter fake;
    std::vector<std::string> others;
    const OtherInput<PerformOptions> other = [&others](const std::string& path, const Options<PerformOptions>& options,
                                                       const std::regex&, bool several,
                                                       std::vector<std::pair<fs::path, std::string>>&)
    {
        if (!path.ends_with(".other"))
        {
            return std::optional<int>();
        }

        others.push_back(Utf8(PathFromUtf8(path).filename()) + (options.quiet && several ? " quiet, several" : ""));
        return std::optional<int>(1);
    };

    const int rc = Run({"fake", "--quiet", Utf8(a), Utf8(b)}, fake.converter, other);

    Check(rc == 1 && others == std::vector<std::string>{"y.other quiet, several"}, "the other converter's input");
    Check(Text(ReadFile(folder.Path() / "x_fake" / "One.mid")) == "MIDI One", "the converter's input");
    Check(!fs::exists(folder.Path() / "y_fake"), "nothing of the other input from the converter");
}

// RunMain runs `run` on the command line as Arguments reads it. On Windows, Arguments reads the process's command line
// in place of argv.
void TestRunMain()
{
    char program[] = "fake";
    char* argv[] = {program, nullptr};
    const std::vector<std::string> arguments = Arguments(1, argv);
    const auto run = [&arguments](const std::vector<std::string>& args)
    {
        return args == arguments ? 3 : 4;
    };

    const int thrown =
        RunMain(1, argv, [](const std::vector<std::string>&) -> int { throw std::runtime_error("broken"); });
    const int returned = RunMain(1, argv, run);

    Check(thrown == 1, "an exception gives exit status 1");
    Check(returned == 3, "the arguments reach the run, and its status comes back");
}

// What ConvertAll prints on the standard output while it converts `names`, each in 500 ms, with lines by time every
// 100 ms.
std::string SlowConversionOutput(const std::vector<std::string>& names, bool quiet)
{
    const TempFolder folder("sequence_export_frame_test");
    std::vector<Sequence> selected;
    for (std::size_t i = 0; i < names.size(); i++)
    {
        selected.push_back({i, names[i]});
    }

    const std::function<FakeConversion(std::size_t)> convert = [&names](std::size_t index)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        FakeConversion c;
        c.midi = Bytes("MIDI " + names[index]);
        c.sf2 = Bytes("SF2 " + names[index]);

        return c;
    };
    const auto run = [&]
    {
        ConvertAll<FakeConversion>(selected, folder.Path(), quiet, "samples", convert, std::chrono::milliseconds(100));
    };

    return OutputOf(stdout, run);
}

// While a sequence converts, a line with its name and place comes whenever no line has come for the interval. --quiet
// turns the lines off, and an empty selection gives none.
void TestConvertingLines()
{
    const std::string output = SlowConversionOutput({"A_SONG", "B_SONG"}, false);
    const std::string quiet = SlowConversionOutput({"A_SONG", "B_SONG"}, true);
    const std::string empty = SlowConversionOutput({}, false);

    std::vector<std::string> lines;
    std::string line;
    for (const char c : output)
    {
        if (c != '\n')
        {
            line.push_back(c);
            continue;
        }

        if (line.starts_with("  converting "))
        {
            lines.push_back(line);
        }
        line.clear();
    }

    Check(!lines.empty(), "a sequence that converts for longer than the interval gives a line");
    Check(std::ranges::is_sorted(lines), "the lines follow the order of the sequences");
    for (const std::string& converting : lines)
    {
        Check(converting == "  converting A_SONG (1 of 2)" || converting == "  converting B_SONG (2 of 2)",
              "a line gives the sequence that converts and its place: " + converting);
    }

    Check(quiet.empty(), "--quiet prints nothing on the standard output");
    Check(empty.starts_with("done: 0 converted, 0 failed, ") && empty.find("converting") == std::string::npos,
          "an empty selection gives no line");
}

// The help that UsageText puts together, with a program's paragraphs and options, in the layout of xsflib's
// docs/command-line.md: the usage line, the paragraphs, the paragraph of the frame, then the options in their order.
void TestUsage()
{
    ArchiveConverter<ntdlib::sar::SoundArchive> c;
    c.program = "xyz2midi";
    c.description = {"xyz2midi converts the sequences of sound archives (.bxsar) to MIDI."};
    c.extension = ".bxsar";

    const std::string text = UsageText(c);

    Check(text ==
              "usage: xyz2midi [options] <archive.bxsar> [<archive.bxsar> ...]\n"
              "\n"
              "xyz2midi converts the sequences of sound archives (.bxsar) to MIDI.\n"
              "\n"
              "Each sequence gets <name>.mid, <name>.sf2 and an SFZ file for each track in\n"
              "sfz/<name>. Shared samples go in sfz/samples. The files go in a folder next to\n"
              "the input, named after it with \"_xyz2midi\" added. You can also drop files on\n"
              "xyz2midi.exe on Windows or Xyz2midi.app on macOS.\n"
              "\n"
              "options:\n"
              "  -o, --output DIR   put the files in DIR (one archive only)\n"
              "  --only REGEX       convert only the sequences whose name matches (for example\n"
              "                     --only BGM)\n"
              "  --loops N          repeat the main loop N times (default 1); MIDI loop markers\n"
              "                     are included for players that support them\n"
              "  --fix-driver-bugs  fix the known bugs of the game's sound driver (default:\n"
              "                     convert them as the game plays them)\n"
              "  --seed N           initial game PRNG state (default 0x12345678)\n"
              "  --var N=V          set variable N (0-15 player, 16-31 global) to V before each\n"
              "                     sequence starts; repeat for more variables\n"
              "  --list             list the sequences, then stop\n"
              "  -q, --quiet        print errors and warnings only\n"
              "  --version          show the version\n"
              "  -h, --help         show this help\n",
          "the help of a converter of sound archives:\n" + text);

    c.seed_help = "initial game random state (default 0x12345678)";
    c.options = {{"--xyz FILE", "read FILE"}};
    c.settings.voice_limit = 24;
    const std::string voices = UsageText(c);

    Check(voices.find("  --seed N           initial game random state (default 0x12345678)\n"
                      "  --var N=V          set variable N (0-15 player, 16-31 global) to V before each\n"
                      "                     sequence starts; repeat for more variables\n"
                      "  --voices N         drop the notes that the game drops for lack of a voice,\n"
                      "                     with N voices (the game has 24 unless it sets another\n"
                      "                     count). The result only approximates the game.\n"
                      "  --voices off       keep every note (default)\n"
                      "  --xyz FILE         read FILE\n"
                      "  --list") != std::string::npos,
          "the program's --seed, then --var, the --voices lines with the console's count and the program's options: " +
              voices);
}

// The help of a converter that isn't of sound archives takes the program's words for its inputs and its example of a
// pattern.
void TestHelpOf()
{
    FakeConverter fake;
    fake.converter.usage_inputs = "<image or set> [...]";
    fake.converter.input_help = "image or set";
    fake.converter.only_example = "0x19";

    const std::string text = HelpOf(fake.converter);

    Check(text.starts_with("usage: fake [options] <image or set> [...]\n\nfake converts the lines of a text file.\n"),
          "the usage line and the description: " + text);
    Check(text.find("put the files in DIR (one image or set only)\n") != std::string::npos &&
              text.find("(for example\n                     --only 0x19)") != std::string::npos,
          "the inputs of -o and the example of --only: " + text);
    Check(text.find("--var") == std::string::npos && text.find("Fake.app on macOS.") != std::string::npos,
          "no --var without the program's help of it, and the app's name: " + text);
}

} // namespace

int main()
{
    TestText();
    TestUniqueFolders();
    TestFiles();
    TestGroupFilesInSarcs();
    TestGroupFilesOfThe3ds();
    TestOptions();
    TestCheckOptions();
    TestVoicesOption();
    TestFixDriverBugs();
    TestOptionsWithPerform();
    TestFixedBugs();
    TestArchiveOptions();
    TestSwitchHasNoVoices();
    TestBatch();
    TestNotConverted();
    TestSequenceMessages();
    TestBatchInputs();
    TestFolderInputs();
    TestFolderInputThroughALink();
    TestOnlyPicksAPieceByItsLabels();
    TestArchiveSequencesWithPieces();
    TestMegaMan9PiecesInAnRsar();
    TestArchiveConverters();
    TestOtherInputs();
    TestRunMain();
    TestConvertingLines();
    TestUsage();
    TestHelpOf();

    return xsflib::testing::Summary("frame");
}
