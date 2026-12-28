#pragma once
#include <cstddef>
#include <cstdint>

namespace fx25 {
struct Burst {
    uint8_t bytes[291]{};
    size_t length{};
};

// NAVIKA to GROUND UI frame. Tag 5 or 7. False if the stuffed frame cannot fit.
bool encode(uint8_t tag, const uint8_t* payload, size_t length, Burst& result);
}
