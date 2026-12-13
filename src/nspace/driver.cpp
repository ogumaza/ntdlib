// SPDX-License-Identifier: MIT

#include "ntdlib/nspace/driver.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "xsflib/ascii.h"
#include "xsflib/binary.h"
#include "xsflib/files.h"

#include "ntdlib/file_paths.h"
#include "ntdlib/nspace/song.h"
#include "ntdlib/ntr/code.h"
#include "ntdlib/ntr/rom.h"

namespace ntdlib::nspace
{

namespace
{

constexpr uint16_t kPackVersion = 2;
constexpr std::size_t kPackHeaderBytes = 8;
constexpr std::size_t kPackEntryBytes = 12;

constexpr std::string_view kBankName = "digitalmusic.smb";
constexpr std::string_view kArchiveName = "sound_all.sdat";
constexpr std::string_view kDefinitionsName = "sound_all.sd";

constexpr std::size_t kShortestName = 3;
constexpr std::size_t kLongestName = 48;

// The indexes of the bank's songs by their hash.
using SongsByHash = std::unordered_map<uint32_t, std::vector<std::size_t>>;

bool IsLetter(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

bool IsWordByte(uint8_t c)
{
    return IsLetter(static_cast<char>(c)) || (c >= '0' && c <= '9') || c == '_';
}

// A file of the file system with the name, matched without case, in any directory.
const ntr::RomFile* FindRomFile(const ntr::Rom& rom, std::string_view name)
{
    const auto named = [&](const ntr::RomFile& f)
    {
        return xsflib::AsciiLower(xsflib::FileNameOf(f.path)) == name;
    };
    const auto file = std::ranges::find_if(rom.Files(), named);

    return file == rom.Files().end() ? nullptr : &*file;
}

// Gives each song of `songs` without a name the first word of `bytes` whose hash is the song's, in upper case
// (FindSongNames).
void AddSongNames(std::span<const uint8_t> bytes, const SongsByHash& songs, std::vector<std::string>& names)
{
    std::size_t at = 0;
    while (at < bytes.size())
    {
        if (!IsWordByte(bytes[at]))
        {
            at++;
            continue;
        }

        const std::size_t start = at;
        while (at < bytes.size() && IsWordByte(bytes[at]))
        {
            at++;
        }
        const std::string_view word(reinterpret_cast<const char*>(&bytes[start]), at - start);
        if (word.size() < kShortestName || word.size() > kLongestName || !std::ranges::any_of(word, IsLetter))
        {
            continue;
        }

        const auto match = songs.find(NameHash(word));
        if (match == songs.end())
        {
            continue;
        }
        for (const std::size_t song : match->second)
        {
            if (names[song].empty())
            {
                names[song] = xsflib::AsciiUpper(std::string(word));
            }
        }
    }
}

SongsByHash SongsOf(const MusicBank& bank)
{
    SongsByHash songs;
    for (std::size_t i = 0; i < bank.songs.size(); i++)
    {
        songs[bank.songs[i].hash].push_back(i);
    }

    return songs;
}

std::optional<DriverInfo> FromRom(const ntr::Rom& rom)
{
    const ntr::RomFile* bank = FindRomFile(rom, kBankName);
    const ntr::RomFile* archive = FindRomFile(rom, kArchiveName);
    if (!bank || !archive)
    {
        return std::nullopt;
    }

    const ntr::RomFile* definitions = FindRomFile(rom, kDefinitionsName);

    return DriverInfo{rom.FileData(bank->id),
                      rom.FileData(archive->id),
                      definitions ? rom.FileData(definitions->id) : std::span<const uint8_t>{},
                      {}};
}

std::optional<DriverInfo> FromPack(const ntr::Rom& rom)
{
    const ntr::RomFile* info = FindRomFile(rom, "fileinfo.bin");
    const ntr::RomFile* names = FindRomFile(rom, "filenames.bin");
    const ntr::RomFile* data = FindRomFile(rom, "filedata.bin");
    if (!info || !names || !data)
    {
        return std::nullopt;
    }

    const FilePack pack = FilePack::Parse(rom.FileData(info->id), rom.FileData(names->id), rom.FileData(data->id));
    const PackFile* bank = pack.Find(kBankName);
    const PackFile* archive = pack.Find(kArchiveName);
    if (!bank || !archive)
    {
        return std::nullopt;
    }

    const PackFile* definitions = pack.Find(kDefinitionsName);

    return DriverInfo{pack.FileData(*bank),
                      pack.FileData(*archive),
                      definitions ? pack.FileData(*definitions) : std::span<const uint8_t>{},
                      {}};
}

} // namespace

FilePack FilePack::Parse(std::span<const uint8_t> info, std::span<const uint8_t> names, std::span<const uint8_t> data)
{
    const xsflib::Reader info_reader(info);
    if (info_reader.Size() < kPackHeaderBytes || !std::ranges::equal(info.first(4), std::string_view("NRF0")))
    {
        throw xsflib::FormatError("not a file pack");
    }
    if (info_reader.U16(4) != kPackVersion)
    {
        throw xsflib::FormatError("file pack version " + std::to_string(info_reader.U16(4)) + ", not 2");
    }

    const xsflib::Reader name_reader(names);
    const uint32_t entries = name_reader.U32(0) / 4;
    const uint16_t directories = info_reader.U16(6);
    info_reader.Sub(kPackHeaderBytes, std::size_t{entries} * kPackEntryBytes);

    FilePack pack;
    pack.data = data;
    for (uint32_t i = directories; i < entries; i++)
    {
        const std::size_t at = kPackHeaderBytes + i * kPackEntryBytes;
        PackFile file{name_reader.CString(name_reader.U32(i * 4), names.size()), info_reader.U32(at),
                      info_reader.U32(at + 4), info_reader.U32(at + 8)};
        if (file.offset > data.size() || file.size > data.size() - file.offset)
        {
            throw xsflib::FormatError("the pack's file " + file.name + " runs past the end of its data");
        }
        pack.files.push_back(std::move(file));
    }

    return pack;
}

const PackFile* FilePack::Find(std::string_view name) const
{
    const auto file = std::ranges::find(files, NameHash(name), &PackFile::hash);

    return file == files.end() ? nullptr : &*file;
}

std::span<const uint8_t> FilePack::FileData(const PackFile& file) const
{
    return data.subspan(file.offset, file.size);
}

std::optional<DriverInfo> FindDriver(const ntr::Rom& rom)
{
    std::optional<DriverInfo> info = FromRom(rom);
    if (!info)
    {
        info = FromPack(rom);
    }
    if (info)
    {
        info->bank = MusicBank::Parse(info->bank_file);
    }

    return info;
}

std::string SongName(const Song& song)
{
    char name[16];
    std::snprintf(name, sizeof(name), "0x%08X", static_cast<unsigned>(song.hash));

    return name;
}

std::vector<std::string> FindSongNames(std::span<const uint8_t> bytes, const MusicBank& bank)
{
    std::vector<std::string> names(bank.songs.size());
    AddSongNames(bytes, SongsOf(bank), names);

    return names;
}

std::vector<std::string> FindSongNames(const ntr::Rom& rom, const MusicBank& bank)
{
    const SongsByHash songs = SongsOf(bank);
    std::vector<std::string> names(bank.songs.size());
    for (const ntr::LoadedCode& code : ntr::Arm9CodeAndOverlays(rom))
    {
        AddSongNames(code.bytes, songs, names);
    }
    AddSongNames(rom.Image(), songs, names);

    return names;
}

} // namespace ntdlib::nspace
