#include "Cc1125.hpp"
#include <cstdio>
struct Port : radio::RadioPort {
    void select(bool) override {}
    bool ready() const override {return false;}
    bool transfer(const uint8_t*,uint8_t*,size_t,uint32_t) override {return false;}
    void resetPin(bool) override {}
    bool hasResetPin() const override {return false;}
    uint32_t millis() const override {return 0;}
    void delayUs(uint32_t) override {}
};
int main() {
    Port p;radio::Cc1125 c(p);
    if(c.startFifoFaultTest(radio::FifoFault::TxUnderflow,1000)!=radio::Error::Unsupported) return 1;
    if(c.startFifoFaultTest(radio::FifoFault::RxOverflow,1000)!=radio::Error::Unsupported) return 1;
    std::puts("PASS: physical FIFO fault injection is disabled by default");
}
