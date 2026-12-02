// SPDX-License-Identifier: MIT

#include "ntdlib/dse/files.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "xsflib/ascii.h"
#include "xsflib/bytes.h"

#include "at7.h"
#include "common/magic.h"
#include "gfsa.h"
#include "ntdlib/disc/cx.h"
#include "ntdlib/disc/error.h"
#include "ntdlib/disc/game.h"
#include "ntdlib/dse/formats.h"
#include "ntdlib/dse/oldest.h"
#include "ntdlib/dse/sets.h"

namespace ntdlib::dse
{

namespace
{

constexpr std::size_t kHeaderSize = 0x40;
constexpr std::size_t kNameAt = 0x20;
constexpr std::size_t kNameSize = 16;

// The SDK's LZ77 data: a type byte of 0x10 before the decompressed size, and at most this much once decompressed.
constexpr uint8_t kLz77 = 0x10;
constexpr std::size_t kMostDecompressed = 16 << 20;

// The most bytes that an AT7 pack unpacks to.
constexpr std::size_t kMostUnpacked = 256 << 20;

struct Kind
{
    const char* magic;
    const char* extension;
    bool big_endian;
};

constexpr Kind kKinds[] = {{"smdl", ".smd", false}, {"swdl", ".swd", false}, {"sedl", ".sed", false},
                           {"smdb", ".smd", true},  {"swdb", ".swd", true},  {"sedb", ".sed", true}};

// The kind of the DSE header at `at`, or nothing.
std::optional<Kind> KindAt(std::span<const uint8_t> bytes, std::size_t at)
{
    if (bytes.size() < kHeaderSize || at > bytes.size() - kHeaderSize)
    {
        return std::nullopt;
    }

    for (const Kind& kind : kKinds)
    {
        if (ntdlib::detail::HasMagic(bytes.subspan(at), kind.magic))
        {
            return kind;
        }
    }

    return std::nullopt;
}

// The size of the DSE file at `at`, when its header is one of version 0x415 or 0x402 and its size fits in `bytes`. A
// file of version 0x402 whose header gives 0 ends with its end chunk (OldestFileSize). Some of Luminous Arc's do. A
// big-endian file is of version 0x415.
std::optional<std::size_t> FileSizeAt(std::span<const uint8_t> bytes, std::size_t at)
{
    const std::optional<Kind> kind = KindAt(bytes, at);
    if (!kind || xsflib::LoadLe32(&bytes[at + 4]) != 0)
    {
        return std::nullopt;
    }

    if (kind->big_endian)
    {
        const std::size_t size = xsflib::LoadBe32(&bytes[at + 8]);
        if (!IsBigEndian(bytes.subspan(at)) || size < kHeaderSize || size > bytes.size() - at)
        {
            return std::nullopt;
        }

        return size;
    }

    const uint16_t version = xsflib::LoadLe16(&bytes[at + 0x0C]);
    if (version == kOldestVersion)
    {
        const std::optional<std::size_t> size = OldestFileSize(bytes.subspan(at));
        return size && *size >= kHeaderSize ? size : std::nullopt;
    }
    if (version != kVersion)
    {
        return std::nullopt;
    }

    const std::size_t size = xsflib::LoadLe32(&bytes[at + 8]);
    if (size < kHeaderSize || size > bytes.size() - at)
    {
        return std::nullopt;
    }

    return size;
}

// The place of the next DSE header of version 0x415 or 0x402, in either byte order, from `from` on, or the end of
// `bytes`. Each magic word starts with 's'.
std::size_t NextFile(std::span<const uint8_t> bytes, std::size_t from)
{
    for (std::size_t at = from; at + kHeaderSize <= bytes.size(); at++)
    {
        const void* s = std::memchr(&bytes[at], 's', bytes.size() - kHeaderSize + 1 - at);
        if (s == nullptr)
        {
            break;
        }

        at = static_cast<std::size_t>(static_cast<const uint8_t*>(s) - bytes.data());
        if (FileSizeAt(bytes, at))
        {
            return at;
        }
    }

    return bytes.size();
}

// The name at 0x20 of the file at `at` of `bytes`, as FindFiles gives it. The field gives no encoding. Each byte
// outside printable ASCII is therefore replaced, and so is each byte that Windows forbids in a file name.
std::string NameAt(std::span<const uint8_t> bytes, std::size_t at, const Kind& kind)
{
    std::string name;
    for (std::size_t i = 0; i < kNameSize; i++)
    {
        const uint8_t byte = bytes[at + kNameAt + i];
        if (byte == 0 || byte == 0xFF)
        {
            break;
        }

        const bool fits = byte > 0x20 && byte < 0x7F && std::strchr("/\\:*?\"<>|", byte) == nullptr;
        name.push_back(fits ? static_cast<char>(byte) : '_');
    }

    if (name.empty())
    {
        char offset[24];
        std::snprintf(offset, sizeof(offset), "0x%zX", at);
        name = offset;
    }
    // The names are often cut short at 16 bytes, inside the extension.
    const std::size_t dot = name.rfind('.');
    if (dot == std::string::npos)
    {
        name += kind.extension;
    }
    else if (const std::string cut = xsflib::AsciiLower(name.substr(dot));
             cut.size() < 4 && std::string_view(kind.extension).starts_with(cut))
    {
        name = name.substr(0, dot) + kind.extension;
    }

    return name;
}

// `name`, or else `name` with _2, _3 and so on before its extension: the first that the pack hasn't given yet. A file
// of the pack can hold a name such as P32_2.SMD itself. `given` holds the names given so far, in lower case. `counts`
// holds the last number of each name.
std::string Numbered(const std::string& name, std::set<std::string>& given, std::map<std::string, int>& counts)
{
    const std::size_t dot = name.rfind('.');
    int& count = counts[xsflib::AsciiLower(name)];
    std::string numbered = name;
    while (!given.insert(xsflib::AsciiLower(numbered)).second)
    {
        count = std::max(count, 1) + 1;
        numbered = name.substr(0, dot) + "_" + std::to_string(count) + name.substr(dot);
    }

    return numbered;
}

} // namespace

std::vector<NamedFile> FindFiles(std::span<const NamedFile> files)
{
    std::vector<NamedFile> found;
    for (const NamedFile& file : files)
    {
        const std::span<const uint8_t> bytes = file.bytes;
        const auto starts_with = [&bytes](const Kind& kind)
        {
            return ntdlib::detail::HasMagic(bytes, kind.magic);
        };
        if (std::ranges::any_of(kKinds, starts_with))
        {
            const std::optional<std::size_t> size = FileSizeAt(bytes, 0);
            if (!size || NextFile(bytes, *size) == bytes.size())
            {
                found.push_back(file);
                continue;
            }
        }

        std::set<std::string> given;
        std::map<std::string, int> counts;
        for (std::size_t at = NextFile(bytes, 0); at < bytes.size(); at = NextFile(bytes, at))
        {
            const std::size_t size = *FileSizeAt(bytes, at);
            const std::string name = Numbered(NameAt(bytes, at, *KindAt(bytes, at)), given, counts);
            found.push_back({file.path + "/" + name, bytes.subspan(at, size)});
            at += size;
        }
    }

    return found;
}

std::vector<NamedFile> Decompressed(std::span<const NamedFile> files, std::vector<std::vector<uint8_t>>& storage)
{
    std::vector<NamedFile> result;
    for (const NamedFile& file : files)
    {
        // An archive's stored files would give FindFiles their DSE files twice.
        if (const std::optional<std::vector<GfsaMember>> members = GfsaMembers(file.bytes))
        {
            for (const GfsaMember& member : *members)
            {
                std::optional<std::vector<uint8_t>> bytes = DecompressLevel5(member.bytes, kMostDecompressed);
                if (bytes && NextFile(*bytes, 0) < bytes->size())
                {
                    storage.push_back(std::move(*bytes));
                    result.push_back({file.path + "/" + member.path, storage.back()});
                }
            }
            continue;
        }

        // An AT7 pack's files that contain DSE files take its place too.
        if (const std::optional<std::vector<uint8_t>> unpacked = UnpackAt7(file.bytes, kMostUnpacked))
        {
            if (const std::optional<std::vector<At7File>> members = At7Files(*unpacked))
            {
                for (const At7File& member : *members)
                {
                    if (NextFile(member.bytes, 0) < member.bytes.size())
                    {
                        storage.emplace_back(member.bytes.begin(), member.bytes.end());
                        result.push_back({file.path + "/" + member.name, storage.back()});
                    }
                }
                continue;
            }
        }

        result.push_back(file);
        if (file.bytes.size() < 4 || file.bytes[0] != kLz77 || (xsflib::LoadLe32(file.bytes.data()) >> 8) < kHeaderSize)
        {
            continue;
        }

        std::vector<uint8_t> bytes;
        try
        {
            bytes = disc::DecompressCx(file.bytes, kMostDecompressed);
        }
        catch (const disc::Error&)
        {
            continue;
        }
        if (NextFile(bytes, 0) < bytes.size())
        {
            storage.push_back(std::move(bytes));
            result.back().bytes = storage.back();
        }
    }

    return result;
}

std::vector<NamedFile> FindRomFiles(const ntr::Rom& rom, std::vector<std::vector<uint8_t>>& storage)
{
    std::vector<NamedFile> named;
    for (const ntr::RomFile& file : rom.Files())
    {
        named.push_back({file.path.empty() ? "file " + std::to_string(file.id) : file.path, rom.FileData(file.id)});
    }

    return FindFiles(Decompressed(named, storage));
}

std::vector<NamedFile> FindGameFiles(const disc::GameFiles& game, std::vector<std::vector<uint8_t>>& storage)
{
    std::vector<NamedFile> found;
    for (const disc::GameFile& game_file : game.files)
    {
        std::vector<uint8_t> bytes = disc::ReadGameFile(game, game_file.path);
        const NamedFile file = {game_file.path, bytes};
        std::vector<std::vector<uint8_t>> decompressed;
        const std::vector<NamedFile> files = FindFiles(Decompressed({&file, 1}, decompressed));

        // Only the bytes that the files point into stay in `storage`. A vector keeps its bytes where they are when it
        // moves.
        const auto in_bytes = [&bytes](const NamedFile& named)
        {
            return !named.bytes.empty() && std::greater_equal<const uint8_t*>()(named.bytes.data(), bytes.data()) &&
                   std::less<const uint8_t*>()(named.bytes.data(), bytes.data() + bytes.size());
        };
        if (std::ranges::any_of(files, in_bytes))
        {
            storage.push_back(std::move(bytes));
        }

        for (std::vector<uint8_t>& kept : decompressed)
        {
            storage.push_back(std::move(kept));
        }

        found.insert(found.end(), files.begin(), files.end());
    }

    return found;
}

} // namespace ntdlib::dse
