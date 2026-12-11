// SPDX-License-Identifier: MIT

// Tests of the cut of an MMF file (ntdlib/musyx/mmf.h) on small synthetic files from testing/mmf_files.h. The expected
// values follow from the layout that the header describes.

#include <cstdint>
#include <string>
#include <vector>

#include "xsflib/bytes.h"
#include "xsflib/testing/check.h"

#include "ntdlib/musyx/mmf.h"
#include "ntdlib/testing/mmf_files.h"

namespace musyx = ntdlib::musyx;
namespace mmf_files = ntdlib::testing::mmf_files;
using xsflib::testing::Check;
using xsflib::testing::ErrorOf;

namespace
{

// Parts whose sizes aren't multiples of 32. Each one then ends before its padding.
mmf_files::MmfContents Contents()
{
    return {.effects = {"Door_Open", "Door_Close"},
            .groups = {"CommonSfx", "<Excluded>", "CommonOrch"},
            .songs = {"Theme", "Chase"},
            .song_groups = {{"Default", "CommonOrch"}},
            .pool = {1, 2, 3, 4, 5},
            .project = std::vector<uint8_t>(33, 0x22),
            .sdir = {7, 7, 7}};
}

// Each name table in its order, the song groups as pairs, and the three parts at their sizes.
void TestCut()
{
    const mmf_files::MmfContents contents = Contents();
    const std::vector<uint8_t> file = mmf_files::Mmf(contents);

    const musyx::Mmf mmf = musyx::CutMmf(file);

    Check(mmf.effects == contents.effects, "the effects' names, by ID");
    Check(mmf.groups == contents.groups, "the groups' names, by ID");
    Check(mmf.songs == contents.songs, "the songs' names, by ID");
    if (Check(mmf.song_groups.size() == 1, "one entry of the table of song groups"))
    {
        Check(mmf.song_groups[0].song == "Default" && mmf.song_groups[0].group == "CommonOrch",
              "the entry pairs a song with a group");
    }

    Check(std::vector<uint8_t>(mmf.pool.begin(), mmf.pool.end()) == contents.pool, "the pool");
    Check(std::vector<uint8_t>(mmf.project.begin(), mmf.project.end()) == contents.project,
          "the project, after the pool's padding");
    Check(std::vector<uint8_t>(mmf.sdir.begin(), mmf.sdir.end()) == contents.sdir, "the sample directory");
}

// A file of another version, a file cut short, and a name past the names fail.
void TestDamaged()
{
    mmf_files::MmfContents other_version = Contents();
    other_version.version = 2;
    const std::vector<uint8_t> file = mmf_files::Mmf(Contents());
    std::vector<uint8_t> short_file = file;
    short_file.resize(short_file.size() - 6);
    std::vector<uint8_t> far_name = file;
    xsflib::StoreBe32(far_name.data() + 0x40, 0x1000);

    const std::string version = ErrorOf([&] { musyx::CutMmf(mmf_files::Mmf(other_version)); });
    const std::string cut = ErrorOf([&] { musyx::CutMmf(short_file); });
    const std::string name = ErrorOf([&] { musyx::CutMmf(far_name); });
    const std::string header = ErrorOf([&] { musyx::CutMmf(std::vector<uint8_t>(file.begin(), file.begin() + 8)); });

    Check(version == "the MMF is version 2, not 3", "another version fails: " + version);
    Check(cut == "the MMF's sample directory runs past the file's end", "a file cut short fails: " + cut);
    Check(name == "a name of the MMF runs past the end of its names", "a name past the names fails: " + name);
    Check(header == "the MMF ends inside its header", "a file shorter than its header fails: " + header);
}

} // namespace

int main()
{
    TestCut();
    TestDamaged();

    return xsflib::testing::Summary("musyx_mmf");
}
