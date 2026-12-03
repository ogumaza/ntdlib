// SPDX-License-Identifier: MIT

// Builds small titles for the Wii's NAND, like WiiWare games, in the unpacked form that LoadGame reads: a folder with
// the title's TMD and its contents. WiiBrew's "Title metadata" and "U8 archive" pages document the TMD and the archives
// in the contents. A test that includes the header links ntdlib::flipper, which lays out the archives.

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "xsflib/bytes.h"
#include "xsflib/sha1.h"

#include "ntdlib/flipper/file_disc.h"
#include "ntdlib/testing/write_file.h"

namespace ntdlib::testing::title_files
{

using Bytes = std::vector<uint8_t>;

// A content of a test title: its record in the TMD, and its data as the title stores it.
struct TestContent
{
    uint32_t id;
    uint16_t index;
    uint16_t type;
    Bytes data;
};

// A test title: its ID, the index of its boot content and its contents. A WiiWare game's title ID has 0x00010001 in
// its high half and the game ID in its low half.
struct TestTitle
{
    uint64_t id;
    uint16_t boot_index;
    std::vector<TestContent> contents;
};

// How a title's folder names its contents.
enum class Naming
{
    kIndex,
    kId,
};

// A U8 archive that contains `files`, by path. With `dot`, the files are in a folder named "." in the root, as in some
// of the SDK's archives.
inline Bytes BuildU8(const std::map<std::string, Bytes>& files, bool dot = false)
{
    ntdlib::flipper::PathFiles paths;
    for (const auto& [path, data] : files)
    {
        paths.emplace_back(dot ? "./" + path : path, data);
    }

    const ntdlib::flipper::FileArchive archive(paths);
    Bytes bytes(static_cast<std::size_t>(archive.Size()));
    if (!archive.Read(0, bytes.data(), bytes.size()))
    {
        throw std::runtime_error("the U8 archive doesn't read");
    }

    return bytes;
}

// The title's TMD, without a signature. Each content's record gives its ID, index, type, size and SHA-1.
inline Bytes BuildTmd(const TestTitle& title)
{
    Bytes tmd(0x1E4 + title.contents.size() * 36, 0);
    xsflib::StoreBe32(&tmd[0], 0x00010001); // RSA-2048
    xsflib::StoreBe64(&tmd[0x18C], title.id);
    xsflib::StoreBe16(&tmd[0x1DE], static_cast<uint16_t>(title.contents.size()));
    xsflib::StoreBe16(&tmd[0x1E0], title.boot_index);
    for (std::size_t i = 0; i < title.contents.size(); ++i)
    {
        const TestContent& content = title.contents[i];
        uint8_t* record = &tmd[0x1E4 + i * 36];
        xsflib::StoreBe32(record, content.id);
        xsflib::StoreBe16(record + 4, content.index);
        xsflib::StoreBe16(record + 6, content.type);
        xsflib::StoreBe64(record + 8, content.data.size());
        const xsflib::Sha1::Digest hash = xsflib::Sha1::Of(content.data);
        std::copy(hash.begin(), hash.end(), record + 16);
    }

    return tmd;
}

// The name of the file of `content` in a title's folder.
inline std::string FileOf(const TestContent& content, Naming naming)
{
    char name[sizeof("00000000.app")];
    std::snprintf(name, sizeof(name), "%08x.app",
                  static_cast<unsigned>(naming == Naming::kIndex ? content.index : content.id));

    return name;
}

// Writes the title into `folder`: its TMD as `tmd_name`, and each content in a file named by its index or its ID.
inline void WriteTitle(const std::filesystem::path& folder, const TestTitle& title, Naming naming = Naming::kIndex,
                       const std::string& tmd_name = "title.tmd")
{
    WriteFile(folder / tmd_name, BuildTmd(title));
    for (const TestContent& content : title.contents)
    {
        WriteFile(folder / FileOf(content, naming), content.data);
    }
}

} // namespace ntdlib::testing::title_files
