// SPDX-License-Identifier: MIT

#include "ntdlib/linear_system.h"

#include <cmath>
#include <cstddef>
#include <utility>
#include <vector>

namespace ntdlib
{

std::vector<double> SolveLinearSystem(std::vector<std::vector<double>> matrix, std::vector<double> vector,
                                      double smallest)
{
    const std::size_t size = vector.size();
    std::vector<bool> used(size);
    for (std::size_t c = 0; c < size; c++)
    {
        std::size_t pivot = c;
        for (std::size_t r = c + 1; r < size; r++)
        {
            if (std::abs(matrix[r][c]) > std::abs(matrix[pivot][c]))
            {
                pivot = r;
            }
        }
        std::swap(matrix[c], matrix[pivot]);
        std::swap(vector[c], vector[pivot]);
        if (std::abs(matrix[c][c]) < smallest)
        {
            continue;
        }

        used[c] = true;
        for (std::size_t r = 0; r < size; r++)
        {
            if (r != c)
            {
                const double factor = matrix[r][c] / matrix[c][c];
                for (std::size_t k = c; k < size; k++)
                {
                    matrix[r][k] -= factor * matrix[c][k];
                }
                vector[r] -= factor * vector[c];
            }
        }
    }

    std::vector<double> x(size);
    for (std::size_t c = 0; c < size; c++)
    {
        x[c] = used[c] ? vector[c] / matrix[c][c] : 0.0;
    }

    return x;
}

} // namespace ntdlib
