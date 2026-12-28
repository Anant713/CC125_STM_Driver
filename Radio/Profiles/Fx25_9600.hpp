#pragma once
#include "Profiles/UserProfile.hpp"

namespace radio::profiles {
// Reuse the BOOSTXL oscillator, synthesizer, PA and analog settings.
// Nominal 25 kHz CC1125 RX filter. Verify analog settings on the bench.
inline Error loadFx25(Cc1125& chip, const PacketConfig& packet) {
    auto e=chip.reset();
    if(e==Error::Ok) e=chip.applyProfile(user);
    if(e==Error::Ok) e=chip.configurePacket(packet);
    ActualModemConfig modem{};
    uint32_t carrier=0;
    if(e==Error::Ok) e=chip.configureModem({9600,4800,25000},modem);
    if(e==Error::Ok) e=chip.setFrequencyHz(869225000,carrier);
    return e;
}
}
