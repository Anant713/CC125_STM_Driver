#pragma once
#include <cstdint>
#include <cstddef>

namespace fx25 {
enum class Result { None, Tag, RsFail, HdlcFail, FcsFail, Frame };
struct Decoder {
    // Feed levels in transmission order. Zero transitions represent ones.
    Result push(bool level);
    uint8_t tag=0, distance=0, corrected=0;
    uint8_t frame[223]{};
    size_t length=0; // AX.25 header and information, excluding FCS
private:
    uint64_t shift=0;
    unsigned seen=0, count=0, k=0;
    bool previous=false;
    uint8_t word[255]{};
    Result decode();
};
}
