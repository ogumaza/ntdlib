// SPDX-License-Identifier: MIT

// The SDK's driver on a sound unit without the ARM7's code: main memory, the sound unit on it, and the driver on the
// unit's registers. A player of a game's sound that runs the driver's frames itself starts from this.

#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "ntdlib/ntr/main_memory.h"
#include "ntdlib/ntr/snd/driver.h"
#include "ntdlib/ntr/sound.h"

namespace ntdlib::ntr::snd
{

// The registers of a sound unit for the driver: each read and write goes to the unit as it is.
class UnitRegisters final : public Registers
{
public:
    // The registers of `unit`, which must outlive them.
    explicit UnitRegisters(SoundUnit& unit) : unit_(unit)
    {
    }

    uint32_t Read(uint32_t address, int size) override
    {
        return unit_.Read(address, size);
    }

    void Write(uint32_t address, int size, uint32_t value) override
    {
        unit_.Write(address, size, value);
    }

private:
    SoundUnit& unit_;
};

class UnitDriver
{
public:
    // Main memory of kMainMemorySize bytes of 0, the sound unit on it, and the driver on the unit's registers. The
    // driver starts with Start.
    UnitDriver() : memory_(kMainMemorySize), unit_(memory_), registers_(unit_), driver_(memory_, registers_)
    {
    }

    UnitDriver(const UnitDriver&) = delete;
    UnitDriver& operator=(const UnitDriver&) = delete;

    // Sets the output's bias to the middle, as the BIOS does before a game starts, and starts the driver
    // (Driver::Start).
    void Start()
    {
        unit_.Write(kSoundBiasRegister, 2, kMiddleBias);
        driver_.Start();
    }

    std::span<uint8_t> Memory()
    {
        return memory_;
    }

    std::span<const uint8_t> Memory() const
    {
        return memory_;
    }

    SoundUnit& Unit()
    {
        return unit_;
    }

    const SoundUnit& Unit() const
    {
        return unit_;
    }

    Driver& SoundDriver()
    {
        return driver_;
    }

    const Driver& SoundDriver() const
    {
        return driver_;
    }

private:
    std::vector<uint8_t> memory_;
    SoundUnit unit_;
    UnitRegisters registers_;
    Driver driver_;
};

} // namespace ntdlib::ntr::snd
