// SPDX-License-Identifier: MIT

// Music that a game plays as several sequences together. A game can start several sequences in one sound frame and play
// them as one piece. Games that play the music of an older console's sound chip play each channel as a sequence. The
// labels of a piece's sequences then share one name, and each ends with its channel's suffix. A rip picks a piece as
// one job (SelectPieceSounds), and measures it by its sequences (MeasurePieces).

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <regex>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "xsflib/cli/length_analysis.h"
#include "xsflib/rip/length.h"

namespace ntdlib
{

// A piece that a game plays as several sequences: its name, and its sequences' sounds, in the order in which the game
// starts them.
struct SoundPiece
{
    std::string name;
    std::vector<uint32_t> sounds;
};

// The suffixes of Mighty Gunvolt Burst's music on the 3DS, one for each channel of the NES's sound chip: the DPCM
// channel, the noise, the two pulse channels and the triangle. The game's table at 0x49f000 gives each of its 27
// pieces' five sounds in that order. The function at 0x2d1b24 starts a piece. It calls 0x2cd2b0 for each channel in
// turn, in one sound frame.
constexpr std::array<std::string_view, 5> kMightyGunvoltBurstChannels = {"_DPCM", "_NOISE", "_P1", "_P2", "_TRI"};

// The suffixes of Mega Man 9's music on the Wii, one for each channel of the NES's sound chip: the two pulse channels,
// the triangle and the noise. The game's table of its 33 pieces (0x802805c0) gives each piece's four sounds in that
// order. The function at 0x800d5564 starts the four in that order, with one call for each. The four start in the same
// sound frame.
constexpr std::array<std::string_view, 4> kMegaMan9Channels = {"_S1", "_S2", "_TR", "_NO"};

// The pieces of `archive`, in the order of their first sounds. A piece's sequences have one name followed by each of
// `suffixes`, in that order. The piece takes that name. Of two sequences with one label, the first counts. `Archive`
// is a sound archive whose Sounds() give each sound's name and type, such as sar::SoundArchive or rsar::SoundArchive.
template <typename Archive>
std::vector<SoundPiece> FindSoundPieces(const Archive& archive, std::span<const std::string_view> suffixes)
{
    std::vector<SoundPiece> pieces;
    if (suffixes.empty())
    {
        return pieces;
    }

    // The sequences by label. A later sequence with an earlier one's label doesn't replace it.
    const auto& sounds = archive.Sounds();
    const auto is_sequence = [&sounds](std::size_t i)
    {
        return sounds[i].type == decltype(sounds[i].type)::kSequence;
    };
    std::map<std::string, uint32_t, std::less<>> sequences;
    for (std::size_t i = 0; i < sounds.size(); i++)
    {
        if (is_sequence(i))
        {
            sequences.emplace(sounds[i].name, static_cast<uint32_t>(i));
        }
    }

    // Each piece starts at its first sequence. Every one of its labels has to be there.
    const std::string_view first = suffixes.front();
    for (std::size_t i = 0; i < sounds.size(); i++)
    {
        const std::string& label = sounds[i].name;
        if (!is_sequence(i) || label.size() <= first.size() || !label.ends_with(first))
        {
            continue;
        }

        SoundPiece piece{label.substr(0, label.size() - first.size()), {}};
        for (const std::string_view suffix : suffixes)
        {
            const auto found = sequences.find(piece.name + std::string(suffix));
            if (found == sequences.end())
            {
                break;
            }

            piece.sounds.push_back(found->second);
        }

        if (piece.sounds.size() == suffixes.size() && piece.sounds.front() == i)
        {
            pieces.push_back(std::move(piece));
        }
    }

    return pieces;
}

// The piece of `pieces` whose first sound is `sound`, or null.
inline const SoundPiece* PieceStartingAt(std::span<const SoundPiece> pieces, std::size_t sound)
{
    for (const SoundPiece& piece : pieces)
    {
        if (!piece.sounds.empty() && piece.sounds.front() == sound)
        {
            return &piece;
        }
    }

    return nullptr;
}

// The jobs of a rip of the sequences of `archive` that --only (`only`) and --bgm (`bgm`) pick, in the order of the
// archive's sounds. A piece of `pieces` makes one job, at its first sound. --only picks it by its name or by any of its
// sequences' labels, and --bgm by any of its sequences. A sequence of a piece makes no job of its own. Every other
// sequence makes a job of its own. `is_music(sound)` tells whether the sound at index `sound` is music.
// `make_job(index, label, sounds)` makes the job of the sounds `sounds`, the first at `index`, named `label`.
// Streams and wave sounds make no job. `Archive` is as FindSoundPieces's.
template <typename Archive, typename IsMusic, typename MakeJob>
auto SelectPieceSounds(const Archive& archive, std::span<const SoundPiece> pieces, const std::regex& only, bool bgm,
                       const IsMusic& is_music, const MakeJob& make_job)
{
    using Job = decltype(make_job(uint32_t{}, std::string(), std::vector<uint32_t>()));
    const auto& sounds = archive.Sounds();
    std::vector<bool> in_piece(sounds.size(), false);
    for (const SoundPiece& piece : pieces)
    {
        for (const uint32_t sound : piece.sounds)
        {
            if (sound < in_piece.size())
            {
                in_piece[sound] = true;
            }
        }
    }

    std::vector<Job> jobs;
    for (std::size_t i = 0; i < sounds.size(); i++)
    {
        const auto index = static_cast<uint32_t>(i);
        if (sounds[i].type != decltype(sounds[i].type)::kSequence)
        {
            continue;
        }

        const SoundPiece* piece = PieceStartingAt(pieces, i);
        if (!piece && in_piece[i])
        {
            continue;
        }

        const std::string& label = piece ? piece->name : sounds[i].name;
        const std::vector<uint32_t> members = piece ? piece->sounds : std::vector<uint32_t>{index};
        bool matches = std::regex_search(label, only);
        bool music = false;
        for (const uint32_t sound : members)
        {
            matches = matches || std::regex_search(sounds[sound].name, only);
            music = music || is_music(sound);
        }

        if (matches && (!bgm || music))
        {
            jobs.push_back(make_job(index, label, members));
        }
    }

    return jobs;
}

// Measures the length of each job of `jobs` on `threads` threads (xsflib::cli::AnalyzeLengths, with `settings`). A job
// has a `label`, an optional `timing` and the sounds that it plays together (`Sounds()`): one sequence, or the
// sequences of a piece. Each sound of a job is measured alone. The job then gets the latest end and the longest fade
// (xsflib::rip::TimingOfPiece). `limit(job, sound)` gives the limit of the analysis of sound `sound` of `job`.
// `make_measure(job, sound, label, limit)` makes the measure of that sound: an item with a `label` and an optional
// `timing`, which `analyze(measure)` analyzes as AnalyzeLengths says. The label of a sound of a piece is its label in
// `archive`, and that of a job of one sound is the job's label.
template <typename Job, typename Archive, typename Limit, typename MakeMeasure, typename Analyze>
void MeasurePieces(std::vector<Job>& jobs, const Archive& archive, unsigned threads, const Limit& limit,
                   const MakeMeasure& make_measure, const Analyze& analyze,
                   const xsflib::cli::AnalysisSettings& settings = {})
{
    using Measure = decltype(make_measure(jobs.front(), uint32_t{}, std::string(), limit(jobs.front(), uint32_t{})));
    std::vector<Measure> measures;
    for (const Job& job : jobs)
    {
        const std::vector<uint32_t> sounds = job.Sounds();
        for (const uint32_t sound : sounds)
        {
            const std::string& label = sounds.size() > 1 ? archive.Sounds()[sound].name : job.label;
            measures.push_back(make_measure(job, sound, label, limit(job, sound)));
        }
    }

    xsflib::cli::AnalyzeLengths(measures, threads, analyze, settings);

    std::size_t next = 0;
    for (Job& job : jobs)
    {
        std::vector<decltype(Measure::timing)> timings;
        for (std::size_t i = job.Sounds().size(); i > 0; i--)
        {
            timings.push_back(measures[next++].timing);
        }

        job.timing = xsflib::rip::TimingOfPiece(timings);
    }
}

} // namespace ntdlib
