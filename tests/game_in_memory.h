// SPDX-License-Identifier: MIT

// A game whose files are in memory, for the tests of readers that take a disc::GameFiles.

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "ntdlib/disc/game.h"

namespace ntdlib::testing
{

// The game's files, by path, and its main.dol. Files() lists the files and reads them from `files`.
struct GameInMemory
{
    std::map<std::string, std::vector<uint8_t>> files;
    std::vector<uint8_t> dol;

    ntdlib::disc::GameFiles Files() const
    {
        ntdlib::disc::GameFiles game;
        game.dol = dol;
        for (const auto& [path, data] : files)
        {
            game.files.push_back({.path = path, .size = data.size()});
        }

        game.read_file = [this](const std::string& path, std::vector<uint8_t>& data)
        {
            const auto found = files.find(path);
            if (found == files.end())
            {
                return false;
            }

            data = found->second;
            return true;
        };

        return game;
    }
};

} // namespace ntdlib::testing
