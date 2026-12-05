// SPDX-License-Identifier: MIT

// Tests of the writers of Krawall's test files (testing/krawall_files.h): the module readers of krawall/module.h read
// back what they write, in the layouts of the build of 2003-09-01 and of the modified build.

#include "ntdlib/testing/krawall_files.h"

#include <cstdint>
#include <vector>

#include "xsflib/mapped_bytes.h"
#include "xsflib/testing/check.h"

#include "ntdlib/krawall/build.h"
#include "ntdlib/krawall/module.h"

namespace
{

namespace krawall = ntdlib::krawall;
namespace krawall_files = ntdlib::testing::krawall_files;

constexpr uint32_t kBase = 0x08000000;

void TestModule(krawall::Build build)
{
    krawall_files::ImageBytes image(kBase);
    const uint32_t pattern = kBase + 0x100;
    const uint32_t header = kBase + 0x1000;
    const krawall_files::Pattern p = {5, krawall_files::LoopingCells()};

    const uint32_t end = krawall_files::WritePattern(image, pattern, p, build);
    krawall_files::WriteModuleHeader(image, header, 2, {pattern}, build);

    // The header: 2 channels, one order of pattern 0, and the test modules' speed and tempo.
    krawall::ModuleInfo module;
    XSFLIB_REQUIRE(krawall::ReadModule(image.View(), build, header, module));
    XSFLIB_CHECK(module.channels == 2 && module.order_count == 1 && module.orders[0] == 0);
    XSFLIB_CHECK(module.speed == krawall_files::kSpeed && module.tempo == krawall_files::kTempo);
    XSFLIB_CHECK(image.View().U32(header + krawall::ModulePatterns(build)) == pattern);

    // The pattern: 5 rows, and the first row's entries from its data: a note with its instrument and volume, then a
    // note with an effect, and the 0 that ends the row.
    XSFLIB_CHECK(krawall::PatternRows(image.View(), build, pattern) == 5);
    uint32_t at = krawall::PatternData(build, pattern);
    const uint8_t flags = image.View().U8(at++);
    const krawall::RowEntry entry = krawall::ReadEntry(image.View(), build, flags, at);
    XSFLIB_CHECK((flags & 0x1F) == 0 && entry.note == 49 && entry.instrument == 1 && entry.volume == 0x50);
    const uint8_t second = image.View().U8(at++);
    const krawall::RowEntry pan = krawall::ReadEntry(image.View(), build, second, at);
    XSFLIB_CHECK((second & 0x1F) == 1 && pan.effect == krawall_files::kPan && pan.effect_op == 0x20);
    XSFLIB_CHECK(image.View().U8(at) == 0);
    XSFLIB_CHECK(end % 4 == 0 && end > at);
}

void TestSamples(krawall::Build build)
{
    krawall_files::ImageBytes image(kBase);
    const uint32_t table = kBase;
    const uint32_t data = kBase + 0x100;

    krawall_files::WriteTestSamples(image, table, data, build);

    // Each sample's points end where its count says, and the next sample starts on the next multiple of 4.
    const uint32_t first = image.View().U32(table);
    const uint32_t second = image.View().U32(table + 4);
    XSFLIB_CHECK(first == data);
    XSFLIB_CHECK(krawall::SampleEnd(image.View(), build, first) ==
                 data + krawall::kSamplePoints + krawall_files::kForwardPoints);
    XSFLIB_CHECK(second == data + krawall::kSamplePoints + krawall_files::kForwardPoints + 2);
    XSFLIB_CHECK(image.View().U32(first + krawall::kSampleLoopLength) == krawall_files::kForwardLoop);
    XSFLIB_CHECK(image.View().U8(second + krawall::kSampleLoop) == 0);
}

} // namespace

int main()
{
    return xsflib::testing::RunTest("krawall_files",
                                    []
                                    {
                                        TestModule(krawall::Build::k2003_09_01);
                                        TestModule(krawall::Build::kModified);
                                        TestSamples(krawall::Build::k2003_09_01);
                                        TestSamples(krawall::Build::kModified);
                                    });
}
