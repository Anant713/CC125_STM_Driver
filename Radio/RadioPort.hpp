#pragma once
#include <cstddef>
#include <cstdint>

namespace radio {
enum class AnalogResult : uint8_t { Ok, Unsupported, Failed };
// Single-owner interface. Calls are made from the main loop, never an ISR.
class RadioPort {
public:
    virtual ~RadioPort() = default;
    virtual void select(bool active) = 0;
    virtual bool ready() const = 0; // SO low after CSn assertion
    virtual bool transfer(const uint8_t* tx, uint8_t* rx, size_t size,
                          uint32_t timeoutMs) = 0;
    virtual void resetPin(bool asserted) = 0; // May be a no-op if not wired
    virtual bool hasResetPin() const = 0;
    virtual uint32_t millis() const = 0;
    virtual void delayUs(uint32_t us) = 0;
    // Optional. Called with CSn HIGH and no SPI activity. Restore MCU MISO mode
    // before returning, including on failure. Return voltage in millivolts.
    virtual bool hasTemperatureAdc() const { return false; }
    virtual AnalogResult readTemperatureMillivolts(float& millivolts) {
        (void)millivolts; return AnalogResult::Unsupported;
    }
};
}
