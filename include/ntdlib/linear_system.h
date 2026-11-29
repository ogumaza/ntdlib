// SPDX-License-Identifier: MIT

// The solution of a small system of linear equations, such as the normal equations of a fit by least squares.

#pragma once

#include <vector>

namespace ntdlib
{

// The x for which `matrix` times x is `vector`, by Gauss-Jordan elimination with partial pivoting. `matrix` is square,
// with a row for each element of `vector`. An unknown whose pivot is under `smallest` in size takes 0: the equations
// can't tell it apart from the others.
std::vector<double> SolveLinearSystem(std::vector<std::vector<double>> matrix, std::vector<double> vector,
                                      double smallest = 1e-9);

} // namespace ntdlib
