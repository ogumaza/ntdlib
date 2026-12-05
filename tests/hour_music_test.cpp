// SPDX-License-Identifier: MIT

// Checks hour_music.h: the range of the hour pieces and the order of the weathers that arrange them.

#include "ntdlib/hour_music.h"

#include "xsflib/testing/check.h"

namespace
{

using xsflib::testing::Check;

void TestHourPieces()
{
    Check(ntdlib::kHourPieceCount == 24, "24 pieces play the hours");
    Check(!ntdlib::IsHourPiece(0), "piece 0 plays no hour");
    Check(ntdlib::IsHourPiece(1) && ntdlib::IsHourPiece(24), "pieces 1 and 24 play hours");
    Check(!ntdlib::IsHourPiece(25), "piece 25 plays no hour");
}

void TestHourWeathers()
{
    Check(ntdlib::kHourWeathers[0].number == 0 && ntdlib::kHourWeathers[0].name == "fine", "fine comes first");
    Check(ntdlib::kHourWeathers[1].number == 2 && ntdlib::kHourWeathers[1].name == "snow", "snow is weather 2");
    Check(ntdlib::kHourWeathers[2].number == 3 && ntdlib::kHourWeathers[2].name == "sakura", "sakura is weather 3");
}

} // namespace

int main()
{
    TestHourPieces();
    TestHourWeathers();

    return xsflib::testing::Summary("hour_music");
}
