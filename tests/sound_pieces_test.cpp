// SPDX-License-Identifier: MIT

// Checks sound_pieces.h on an archive made up here: the pieces that a set of channel suffixes finds, the sequences that
// they need, the lookup by a piece's first sound, the selection of a rip's jobs and the measure of a piece.

#include "ntdlib/sound_pieces.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <regex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "xsflib/testing/check.h"

namespace
{

using xsflib::testing::Check;

// A stand-in for a sound archive: the sounds that FindSoundPieces reads.
struct FakeArchive
{
    enum class SoundType
    {
        kSequence,
        kStream,
    };

    struct Sound
    {
        SoundType type = SoundType::kSequence;
        std::string name;
    };

    const std::vector<Sound>& Sounds() const
    {
        return sounds;
    }

    std::vector<Sound> sounds;
};

// An archive of sequences named `names`, but for the sound at `stream`, a stream.
FakeArchive ArchiveWithStream(const std::vector<std::string>& names, std::size_t stream)
{
    FakeArchive archive;
    for (std::size_t i = 0; i < names.size(); i++)
    {
        archive.sounds.push_back(
            {i == stream ? FakeArchive::SoundType::kStream : FakeArchive::SoundType::kSequence, names[i]});
    }

    return archive;
}

constexpr std::array<std::string_view, 2> kChannels = {"_A", "_B"};

void TestPieces()
{
    // ONE has both channels, though its second comes first. TWO has a stream for its second channel. THREE has only
    // its first. A second ONE_A doesn't start a piece, and neither does _A, a channel's suffix with no name before it.
    const FakeArchive archive = ArchiveWithStream({"ONE_B", "ONE_A", "TWO_A", "TWO_B", "THREE_A", "ONE_A", "_A"}, 3);

    const std::vector<ntdlib::SoundPiece> pieces = ntdlib::FindSoundPieces(archive, kChannels);

    Check(pieces.size() == 1, "only a piece with every channel's sequence counts");
    Check(!pieces.empty() && pieces[0].name == "ONE" && pieces[0].sounds == std::vector<uint32_t>{1, 0},
          "a piece's sounds come in the order of the suffixes");
}

void TestNoSuffixes()
{
    const FakeArchive archive{{{.name = "ONE_A"}}};

    Check(ntdlib::FindSoundPieces(archive, std::span<const std::string_view>()).empty(), "no suffixes find no piece");
}

void TestPieceStartingAt()
{
    const std::vector<ntdlib::SoundPiece> pieces = {{"ONE", {3, 4}}, {"TWO", {7, 2}}};

    const ntdlib::SoundPiece* two = ntdlib::PieceStartingAt(pieces, 7);
    const ntdlib::SoundPiece* none = ntdlib::PieceStartingAt(pieces, 4);

    Check(two != nullptr && two->name == "TWO", "a piece is found by its first sound");
    Check(none == nullptr, "a piece's later sound starts no piece");
}

// A job of a rip for SelectPieceSounds and MeasurePieces: the sounds that it plays together, and its timing.
struct PieceJob
{
    uint32_t index = 0;
    std::string label;
    std::vector<uint32_t> sounds;
    std::optional<xsflib::rip::Timing> timing;

    std::vector<uint32_t> Sounds() const
    {
        return sounds;
    }
};

PieceJob MakeJob(uint32_t index, const std::string& label, const std::vector<uint32_t>& sounds)
{
    return {index, label, sounds, std::nullopt};
}

// The labels of `jobs`, each followed by its sounds.
std::vector<std::string> JobsText(const std::vector<PieceJob>& jobs)
{
    std::vector<std::string> text;
    for (const PieceJob& job : jobs)
    {
        std::string line = job.label + ":";
        for (const uint32_t sound : job.sounds)
        {
            line += " " + std::to_string(sound);
        }

        text.push_back(line);
    }

    return text;
}

// A piece makes one job at its first sound, and its other sounds make none. --only picks a piece by its name or by a
// sequence's label, and --bgm by any of its sequences. A stream makes no job.
void TestSelectPieceSounds()
{
    const FakeArchive archive = ArchiveWithStream({"ONE_B", "ONE_A", "SOLO", "STREAM", "TWO_A", "TWO_B"}, 3);
    const std::vector<ntdlib::SoundPiece> pieces = {{"ONE", {1, 0}}, {"TWO", {4, 5}}};
    const auto all_music = [](uint32_t)
    {
        return true;
    };
    const auto music_5 = [](uint32_t sound)
    {
        return sound == 5;
    };
    const auto select = [&](const std::string& only, bool bgm, const auto& is_music)
    {
        return JobsText(ntdlib::SelectPieceSounds(archive, std::span<const ntdlib::SoundPiece>(pieces),
                                                  std::regex(only), bgm, is_music, MakeJob));
    };

    Check(select("", false, all_music) == std::vector<std::string>{"ONE: 1 0", "SOLO: 2", "TWO: 4 5"},
          "a job for each piece and for each sequence outside a piece");
    Check(select("^ONE$", false, all_music) == std::vector<std::string>{"ONE: 1 0"}, "--only picks a piece by name");
    Check(select("TWO_B", false, all_music) == std::vector<std::string>{"TWO: 4 5"},
          "--only picks a piece by a sequence's label");
    Check(select("", true, music_5) == std::vector<std::string>{"TWO: 4 5"},
          "--bgm picks a piece with music in any of its sequences");
}

// Each sound of a piece is measured alone, with the limit for it and the label of the sound. The piece gets the
// latest end. A job of one sound is measured under the job's label.
void TestMeasurePieces()
{
    const FakeArchive archive{{{.name = "ONE_A"}, {.name = "ONE_B"}, {.name = "SOLO"}}};
    std::vector<PieceJob> jobs = {MakeJob(0, "ONE", {0, 1}), MakeJob(2, "SOLO", {2})};
    struct Measure
    {
        uint32_t sound = 0;
        std::string label;
        xsflib::rip::Limit limit = xsflib::rip::Limit::kDefault;
        std::optional<xsflib::rip::Timing> timing;
    };
    std::vector<std::string> measured;
    const auto limit = [](const PieceJob& job, uint32_t)
    {
        return job.sounds.size() > 1 ? xsflib::rip::Limit::kLong : xsflib::rip::Limit::kDefault;
    };
    const auto make_measure = [](const PieceJob&, uint32_t sound, const std::string& label, xsflib::rip::Limit limit)
    {
        return Measure{sound, label, limit, std::nullopt};
    };
    const auto analyze = [&measured](Measure& measure)
    {
        measured.push_back(measure.label + (measure.limit == xsflib::rip::Limit::kLong ? " long" : " default"));
        measure.timing = xsflib::rip::EndAt(1000 * (measure.sound + 1), 1.0);

        return true;
    };
    std::FILE* null_device = std::tmpfile();

    ntdlib::MeasurePieces(jobs, archive, 1, limit, make_measure, analyze, {.stream = null_device});
    std::fclose(null_device);

    Check(measured == std::vector<std::string>{"ONE_A long", "ONE_B long", "SOLO default"},
          "each sound is measured alone, with its label and limit");
    Check(jobs[0].timing && jobs[0].timing->length_ms == 2000, "the piece ends with its latest sound");
    Check(jobs[1].timing && jobs[1].timing->length_ms == 3000, "a job of one sound gets its timing");
}

} // namespace

int main()
{
    TestPieces();
    TestNoSuffixes();
    TestPieceStartingAt();
    TestSelectPieceSounds();
    TestMeasurePieces();

    return xsflib::testing::Summary("sound_pieces");
}
