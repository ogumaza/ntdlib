// SPDX-License-Identifier: MIT

// Checks SolveLinearSystem in linear_system.h: a system whose first pivot is 0, the normal equations of a fit that
// passes exactly through its points, and a system in which one unknown can't be told apart from another.

#include "ntdlib/linear_system.h"

#include <cmath>
#include <cstddef>
#include <vector>

#include "xsflib/testing/check.h"

namespace
{

using ntdlib::SolveLinearSystem;
using xsflib::testing::Check;

bool Near(const std::vector<double>& x, const std::vector<double>& expected)
{
    if (x.size() != expected.size())
    {
        return false;
    }
    for (std::size_t i = 0; i < x.size(); i++)
    {
        if (std::abs(x[i] - expected[i]) > 1e-12)
        {
            return false;
        }
    }
    return true;
}

void TestPivoting()
{
    // 2y + z = 4, x + y + z = 4 and 3x - z = 1 hold at x = 1, y = 1 and z = 2.
    const std::vector<double> x = SolveLinearSystem({{0, 2, 1}, {1, 1, 1}, {3, 0, -1}}, {4, 4, 1});
    Check(Near(x, {1, 1, 2}), "a system whose first pivot is 0 swaps its rows");
}

void TestNormalEquations()
{
    // y = 2 + 3t at t = 0, 1, 2 and 3. The normal equations of the line give its two coefficients.
    const std::vector<double> t = {0, 1, 2, 3};
    std::vector<std::vector<double>> m(2, std::vector<double>(2));
    std::vector<double> v(2);
    for (double ti : t)
    {
        const double terms[2] = {1.0, ti};
        for (std::size_t r = 0; r < 2; r++)
        {
            for (std::size_t c = 0; c < 2; c++)
            {
                m[r][c] += terms[r] * terms[c];
            }
            v[r] += terms[r] * (2.0 + 3.0 * ti);
        }
    }
    Check(Near(SolveLinearSystem(m, v), {2, 3}), "the normal equations of a line give its coefficients");
}

void TestDependentUnknown()
{
    // The second column is twice the first. The first unknown takes the whole solution and the second takes 0.
    const std::vector<double> x = SolveLinearSystem({{1, 2}, {2, 4}}, {3, 6});
    Check(Near(x, {3, 0}), "an unknown that the equations can't tell apart from another takes 0");
}

} // namespace

int main()
{
    TestPivoting();
    TestNormalEquations();
    TestDependentUnknown();

    return xsflib::testing::Summary("linear_system");
}
