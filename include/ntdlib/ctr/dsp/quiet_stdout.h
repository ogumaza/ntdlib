// SPDX-License-Identifier: MIT

// Teakra prints unmodelled MMIO accesses to stdout. A tool that wants a clean stdout calls SilenceStdout() and writes
// its output to the stream that SilenceStdout returns, through xsflib::cli::SetOutput, or to stderr or files.

#pragma once

#include <cstdio>

#if defined(_WIN32)
#include <io.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace ntdlib::ctr
{

// Sends stdout to the null device, and returns a stream on what stdout was before, for the output that a user asked
// for. Returns null when stdout was closed: xsflib::cli::SetOutput then keeps stdout, and the output goes nowhere, as
// before.
inline std::FILE* SilenceStdout()
{
    std::fflush(stdout);
#if defined(_WIN32)
    const int descriptor = _fileno(stdout);
    const int saved = descriptor >= 0 ? _dup(descriptor) : -1;
    std::freopen("NUL", "w", stdout);

    return saved >= 0 ? _fdopen(saved, "w") : nullptr;
#else
    const int saved = dup(1);

    // A tool started with stdout closed gets descriptor 1 for the null device itself. That descriptor stays open. If it
    // were closed, the next file that the tool opens would take descriptor 1 and receive Teakra's messages.
    const int fd = open("/dev/null", O_WRONLY);
    if (fd >= 0 && fd != 1)
    {
        dup2(fd, 1);
        close(fd);
    }

    return saved >= 0 ? fdopen(saved, "w") : nullptr;
#endif
}

} // namespace ntdlib::ctr
