// SPDX-License-Identifier: MIT

#include "ntdlib/musyx/mmf.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "xsflib/binary.h"

#include "ntdlib/rounding.h"

namespace ntdlib::musyx
{
namespace
{

constexpr uint32_t kVersion = 3;
constexpr std::size_t kHeaderWords = 9, kFirstPart = 0x40, kPartAlignment = 32;

// The words of the header, in the file's order.
enum HeaderWord : std::size_t
{
    kVersionWord,
    kEffectCount,
    kGroupCount,
    kSongCount,
    kSongGroupWords,
    kNamesSize,
    kPoolSize,
    kProjectSize,
    kSdirSize,
};

// Cuts the parts of an MMF file in their order. Each part starts on a multiple of 32 bytes.
class Parts
{
public:
    explicit Parts(std::span<const uint8_t> file) : file_(file)
    {
    }

    // The next part, of `size` bytes. Throws FormatError, naming `what`, if it runs past the file's end.
    std::span<const uint8_t> Next(std::size_t size, const char* what)
    {
        if (next_ > file_.size() || size > file_.size() - next_)
        {
            throw xsflib::FormatError(std::string("the MMF's ") + what + " runs past the file's end");
        }

        const std::span<const uint8_t> part = file_.subspan(next_, size);
        next_ += AlignUp(size, kPartAlignment);

        return part;
    }

    // The next part, a table of `count` words.
    std::span<const uint8_t> NextTable(uint32_t count, const char* what)
    {
        if (count > file_.size() / 4)
        {
            throw xsflib::FormatError(std::string("the MMF's ") + what + " runs past the file's end");
        }

        return Next(std::size_t{count} * 4, what);
    }

private:
    std::span<const uint8_t> file_;
    std::size_t next_ = kFirstPart;
};

// The names that the words of `table` give, each the offset of a name in `names`.
std::vector<std::string> NamesOf(std::span<const uint8_t> table, std::span<const uint8_t> names)
{
    std::vector<std::string> found;
    for (std::size_t i = 0; i < table.size(); i += 4)
    {
        const uint32_t offset = xsflib::LoadBe32(table.data() + i);
        const auto start = names.begin() + std::min<std::size_t>(offset, names.size());
        const auto end = std::find(start, names.end(), uint8_t{0});
        if (offset >= names.size() || end == names.end())
        {
            throw xsflib::FormatError("a name of the MMF runs past the end of its names");
        }

        found.emplace_back(start, end);
    }

    return found;
}

} // namespace

Mmf CutMmf(std::span<const uint8_t> file)
{
    if (file.size() < kHeaderWords * 4)
    {
        throw xsflib::FormatError("the MMF ends inside its header");
    }

    std::array<uint32_t, kHeaderWords> header{};
    for (std::size_t i = 0; i < kHeaderWords; i++)
    {
        header[i] = xsflib::LoadBe32(file.data() + i * 4);
    }
    if (header[kVersionWord] != kVersion)
    {
        throw xsflib::FormatError("the MMF is version " + std::to_string(header[kVersionWord]) + ", not 3");
    }

    Parts parts(file);
    const std::span<const uint8_t> effects = parts.NextTable(header[kEffectCount], "table of effects");
    const std::span<const uint8_t> groups = parts.NextTable(header[kGroupCount], "table of groups");
    const std::span<const uint8_t> songs = parts.NextTable(header[kSongCount], "table of songs");
    const std::span<const uint8_t> song_groups = parts.NextTable(header[kSongGroupWords], "table of song groups");
    const std::span<const uint8_t> names = parts.Next(header[kNamesSize], "names");

    Mmf mmf;
    mmf.effects = NamesOf(effects, names);
    mmf.groups = NamesOf(groups, names);
    mmf.songs = NamesOf(songs, names);
    const std::vector<std::string> pairs = NamesOf(song_groups, names);
    for (std::size_t i = 0; i + 1 < pairs.size(); i += 2)
    {
        mmf.song_groups.push_back({.song = pairs[i], .group = pairs[i + 1]});
    }

    mmf.pool = parts.Next(header[kPoolSize], "pool");
    mmf.project = parts.Next(header[kProjectSize], "project");
    mmf.sdir = parts.Next(header[kSdirSize], "sample directory");

    return mmf;
}

} // namespace ntdlib::musyx
