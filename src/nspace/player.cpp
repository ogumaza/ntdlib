// SPDX-License-Identifier: MIT

#include "ntdlib/nspace/player.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "xsflib/binary.h"

#include "ntdlib/nspace/song.h"
#include "ntdlib/sdat/decode.h"
#include "ntdlib/sdat/formats.h"

namespace ntdlib::nspace
{

namespace
{

sdat::Stream StreamOf(const sdat::Archive& archive, uint32_t index)
{
    if (index >= archive.streams.size() || !archive.streams[index])
    {
        throw xsflib::FormatError("the sound archive has no stream " + std::to_string(index));
    }

    return sdat::Stream::Parse(archive.File(archive.streams[index]->file_id & sdat::kFileIdBits));
}

// The streams of a playlist, each once, and their common rate.
std::vector<sdat::Stream> StreamsOf(const sdat::Archive& archive, const Playlist& playlist, uint16_t& sample_rate)
{
    if (playlist.streams.empty() || playlist.loop >= playlist.streams.size())
    {
        throw xsflib::FormatError("the playlist has no streams, or a loop past them");
    }

    std::vector<sdat::Stream> streams;
    streams.reserve(playlist.streams.size());
    for (const uint32_t index : playlist.streams)
    {
        streams.push_back(StreamOf(archive, index));
        if (streams.back().channels < 1 || streams.back().channels > 2)
        {
            throw xsflib::FormatError("stream " + std::to_string(index) + " has " +
                                      std::to_string(streams.back().channels) + " channels");
        }
        if (streams.back().sample_rate != streams.front().sample_rate)
        {
            throw xsflib::FormatError("the song's streams play at different rates");
        }
    }
    sample_rate = streams.front().sample_rate;

    return streams;
}

bool Silent(const std::vector<int16_t>& samples)
{
    return std::ranges::all_of(samples, [](int16_t sample) { return sample == 0; });
}

} // namespace

Playlist PlaylistOf(const MusicBank& bank, const Song& song, bool from_loop)
{
    const std::span<const SongRef> refs = bank.RefsOf(song);
    if (refs.empty() || song.loop_ref >= refs.size())
    {
        throw xsflib::FormatError("the song has no refs, or a loop ref past them");
    }

    Playlist playlist;
    for (std::size_t i = from_loop ? song.loop_ref : 0; i < refs.size(); i++)
    {
        if (i == song.loop_ref)
        {
            playlist.loop = playlist.streams.size();
        }
        playlist.streams.insert(playlist.streams.end(), std::max<uint32_t>(refs[i].plays, 1), refs[i].stream);
    }

    return playlist;
}

SongLength LengthOf(const sdat::Archive& archive, const Playlist& playlist)
{
    SongLength length;
    const std::vector<sdat::Stream> streams = StreamsOf(archive, playlist, length.sample_rate);
    for (std::size_t i = 0; i < streams.size(); i++)
    {
        (i < playlist.loop ? length.intro : length.loop) += streams[i].samples;
    }

    return length;
}

SongAudio RenderSong(const sdat::Archive& archive, const Playlist& playlist)
{
    SongAudio audio;
    const std::vector<sdat::Stream> streams = StreamsOf(archive, playlist, audio.sample_rate);
    const auto most = std::ranges::max(streams, {}, &sdat::Stream::channels);
    audio.channels.resize(most.channels);

    audio.silent_loop = true;
    for (std::size_t i = 0; i < streams.size(); i++)
    {
        if (i == playlist.loop)
        {
            audio.loop_start = audio.channels.front().size();
        }

        std::vector<std::vector<int16_t>> decoded;
        for (uint32_t channel = 0; channel < streams[i].channels; channel++)
        {
            decoded.push_back(sdat::DecodeStream(streams[i], channel));
        }
        if (decoded.size() < audio.channels.size())
        {
            // A mono stream at the centre: half its level on each side.
            for (int16_t& sample : decoded.front())
            {
                sample = static_cast<int16_t>(sample / 2);
            }
            decoded.resize(audio.channels.size(), decoded.front());
        }

        for (std::size_t channel = 0; channel < audio.channels.size(); channel++)
        {
            audio.channels[channel].insert(audio.channels[channel].end(), decoded[channel].begin(),
                                           decoded[channel].end());
        }
        if (i >= playlist.loop)
        {
            audio.silent_loop = audio.silent_loop && std::ranges::all_of(decoded, Silent);
        }
    }

    return audio;
}

} // namespace ntdlib::nspace
