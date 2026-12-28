#include "Cc1125.hpp"
#include "Profiles/Fx25_9600.hpp"
#include "Registers.hpp"
#include "Profiles/Studio1k2.hpp"
#include "Profiles/UserProfile.hpp"
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <vector>
#include <array>
#include <cmath>
#include <cstring>

#define CHECK(x) do { if(!(x)) {std::fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x);std::exit(1);} } while(0)
using namespace radio;
struct FakePort final : RadioPort {
    std::array<uint8_t,0x3000> regs{};
    std::deque<uint8_t> rx;
    std::vector<uint8_t> tx;
    std::vector<std::vector<uint8_t>> traces;
    std::vector<uint8_t> trace;
    uint64_t us=0;
    bool selected=false,notReady=false,broken=false,failOnce=false;
    bool reading=false,burst=false,fifo=false,extended=false;
    int phase=0;
    uint16_t address=0;
    uint8_t part=0x58;
    unsigned transactions=0;
    unsigned calibrations=0;
    bool stuckCalibration=false,midWins=false;
    bool adcPresent=true,breakRestoration=false;
    float temperatureMv=794.78f;
    AnalogResult adcResult=AnalogResult::Ok;
    int failWriteAddress=-1;
    FakePort(){defaults();}
    void defaults() {
        regs.fill(0);regs[reg::PARTNUMBER]=part;regs[reg::PARTVERSION]=0x21;
        regs[reg::MARCSTATE]=1;regs[reg::SETTLING_CFG]=0x0B;
        regs[reg::SYNC_CFG0]=0x17;regs[reg::PKT_CFG1]=5;
        regs[reg::MDMCFG1]=0x46;regs[reg::RFEND_CFG1]=0x0F;
        rx.clear();tx.clear();
    }
    void select(bool active) override {
        if(active) {CHECK(!selected);selected=true;phase=0;trace.clear();++transactions;}
        else {if(selected) traces.push_back(trace);selected=false;}
    }
    bool ready() const override {return !notReady;}
    uint8_t read(uint16_t a) {
        if(a==reg::NUM_RXBYTES) return uint8_t(rx.size());
        if(a==reg::NUM_TXBYTES) return uint8_t(tx.size());
        return regs[a];
    }
    void strobe(uint8_t c) {
        switch(c) {
        case 0x30:defaults();break;
        case 0x33:
            ++calibrations;
            regs[reg::MARCSTATE]=stuckCalibration?5:1;
            regs[reg::FS_VCO2]=uint8_t(calibrations%2?(midWins?10:30):20);
            regs[reg::FS_VCO4]=uint8_t(calibrations%2?0xA1:0xB2);
            regs[reg::FS_CHP]=uint8_t(calibrations%2?0x21:0x22);
            break;
        case 0x34:regs[reg::MARCSTATE]=13;break;
        case 0x35:
            // An incomplete variable-length FIFO becomes TX_FIFO_ERR.
            regs[reg::MARCSTATE]=(!tx.empty() && (regs[reg::PKT_CFG0]&0x60)==0x20 && tx.size()<size_t(tx[0])+1)?22:19;
            break;
        case 0x36:if(regs[reg::MARCSTATE]!=17 && regs[reg::MARCSTATE]!=22) regs[reg::MARCSTATE]=1;break;
        case 0x3A:rx.clear();regs[reg::MARCSTATE]=1;break;
        case 0x3B:tx.clear();regs[reg::MARCSTATE]=1;break;
        case 0x39:regs[reg::MARCSTATE]=0;break;
        case 0x3D:if(regs[reg::MARCSTATE]==0) regs[reg::MARCSTATE]=1;break;
        default:break;
        }
    }
    bool transfer(const uint8_t* out,uint8_t* in,size_t n,uint32_t) override {
        CHECK(selected);
        if(broken || failOnce) {failOnce=false;return false;}
        for(size_t i=0;i<n;++i) {
            const uint8_t b=out[i];in[i]=0;trace.push_back(b);us+=7;
            if(phase==0) {
                address=b&0x3F;reading=bool(b&0x80);burst=bool(b&0x40);
                fifo=address==0x3F;extended=address==0x2F;
                if(address>=0x30 && address<=0x3D) {strobe(uint8_t(address));phase=3;}
                else phase=extended?1:2;
            } else if(phase==1) {address=uint16_t(0x2F00|b);phase=2;}
            else if(phase==2) {
                if(fifo) {
                    if(reading) {CHECK(!rx.empty());in[i]=rx.front();rx.pop_front();}
                    else tx.push_back(b);
                } else {
                    if(!reading && address==failWriteAddress) {failWriteAddress=-1;return false;}
                    if(reading) in[i]=read(address);else regs[address]=b;
                    if(burst) ++address;
                }
            } else CHECK(false);
        }
        return true;
    }
    void resetPin(bool) override {}
    bool hasResetPin() const override {return false;}
    uint32_t millis() const override {return uint32_t(us/1000);}
    void delayUs(uint32_t value) override {us+=value;}
    bool hasTemperatureAdc() const override {return adcPresent;}
    AnalogResult readTemperatureMillivolts(float& mv) override {
        CHECK(!selected);
        CHECK(regs[reg::IOCFG1]==0x80 && regs[reg::ATEST]==0x2A &&
              regs[reg::ATEST_MODE]==0x0C && regs[reg::GBIAS1]==7);
        if(breakRestoration) failWriteAddress=reg::IOCFG1;
        mv=temperatureMv;return adcResult;
    }
    void finishTx(){tx.clear();regs[reg::MARCSTATE]=1;}
    void receive(const std::vector<uint8_t>& bytes,bool crc=true,bool variable=true) {
        if(variable) rx.push_back(uint8_t(bytes.size()));
        for(auto b:bytes) rx.push_back(b);
        rx.push_back(52);rx.push_back(uint8_t((crc?0x80:0)|12));
        regs[reg::MARCSTATE]=1;
    }
};
struct Fixture {
    FakePort port;Cc1125 chip{port};PacketConfig packet;
    Fixture(){CHECK(chip.begin()==Error::Ok);CHECK(chip.applyProfile(profiles::studio1k2)==Error::Ok);
        packet.preambleBytes=3;CHECK(chip.configurePacket(packet)==Error::Ok);}
};
void protocolAndConfig() {
    Fixture f;
    CHECK(f.port.regs[reg::PREAMBLE_CFG1]==0x14);
    CHECK(f.port.regs[reg::PKT_CFG0]==0x20);
    CHECK(f.port.regs[reg::PKT_CFG1]==0x05);
    CHECK(f.port.regs[reg::IOCFG0]==0x40); // TCXO control preserved
    CHECK(f.port.regs[reg::SYNC3]==0x93);
    CHECK(f.port.regs[reg::SYNC_CFG1]==0x0B);
    Identity id;CHECK(f.chip.readIdentity(id)==Error::Ok);CHECK(id.part==0x58);
    bool extended=false;
    for(const auto& t:f.port.traces) if(t.size()==3 && t[0]==0xAF && t[1]==0x8F) extended=true;
    CHECK(extended);CHECK(!f.port.selected);
    ActualModemConfig actual{};
    CHECK(f.chip.configureModem({1200,4000,15625},actual)==Error::Ok);
    CHECK(std::fabs(actual.bitRate-1200)<0.1);CHECK(std::fabs(actual.deviationHz-4000)<10);
    CHECK(actual.bandwidthHz==15625);
    CHECK(f.port.regs[reg::SYMBOL_RATE2]==0x3F);
    CHECK(f.port.regs[reg::DEVIATION_M]==0xA3);
    CHECK(f.port.regs[reg::MODCFG_DEV_E]==0x0A);
    CHECK(f.chip.configureModem({50000,25000,1000},actual)==Error::InvalidArgument);
    uint32_t frequency=0;
    CHECK(f.chip.setFrequencyHz(869525000,frequency)==Error::Ok);
    CHECK(std::abs(int64_t(frequency)-869525000)<100);
    CHECK(f.port.regs[reg::FREQ2]==0x56 && f.port.regs[reg::FREQ1]==0xF3 && f.port.regs[reg::FREQ0]==0xD7);
    CHECK(f.chip.setFrequencyHz(434000000,frequency)==Error::InvalidArgument);
    CHECK(f.chip.setTxPower(64)==Error::InvalidArgument);
    CHECK(f.chip.setTxPower(29)==Error::Ok);
    CHECK((f.port.regs[reg::PA_CFG2]&63)==29);
}
void packetTxRx() {
    Fixture f;uint8_t bytes[120];for(size_t i=0;i<120;++i) bytes[i]=uint8_t(i);
    CHECK(f.chip.startTransmit(bytes,19,1000)==Error::Ok);
    CHECK(f.port.tx.size()==20 && f.port.tx[0]==0x13);
    CHECK(std::memcmp(f.port.tx.data()+1,bytes,19)==0);
    CHECK(f.chip.configurePacket(f.packet)==Error::Busy);
    CHECK(f.chip.startReceive(1000)==Error::Busy);
    f.port.finishTx();f.chip.process();CHECK(f.chip.getEvent().kind==EventKind::Transmitted);
    CHECK(f.chip.startTransmit(bytes,121,1000)==Error::InvalidArgument);
    CHECK(f.chip.startTransmit(bytes,0,1000)==Error::InvalidArgument);
    for(size_t n: {size_t(1),size_t(19),size_t(120)}) {
        CHECK(f.chip.startReceive(1000)==Error::Ok);
        f.port.receive(std::vector<uint8_t>(bytes,bytes+n));f.chip.process();
        CHECK(f.chip.getEvent().kind==EventKind::PacketReceived);
        PacketInfo info{};uint8_t got[120]{};
        CHECK(f.chip.readPacket(got,n-1,info)==Error::BufferTooSmall);
        CHECK(f.chip.startReceive(1000)==Error::Busy);
        CHECK(f.chip.readPacket(got,sizeof(got),info)==Error::Ok);
        CHECK(info.length==n && info.crcOk && info.crcChecked && info.rssiDbm==-50 && info.lqi==12);
        CHECK(std::memcmp(bytes,got,n)==0);
    }
    f.packet.lengthMode=LengthMode::Fixed;f.packet.maxPayload=19;
    CHECK(f.chip.configurePacket(f.packet)==Error::Ok);
    CHECK(f.chip.startTransmit(bytes,18,1000)==Error::InvalidArgument);
    CHECK(f.chip.startTransmit(bytes,19,1000)==Error::Ok);CHECK(f.port.tx.size()==19 && f.port.tx[0]==0);
    f.port.finishTx();f.chip.process();f.chip.getEvent();
    CHECK(f.chip.startReceive(1000)==Error::Ok);
    f.port.receive(std::vector<uint8_t>(bytes,bytes+19),true,false);f.chip.process();
    PacketInfo info{};CHECK(f.chip.readPacket(bytes,sizeof(bytes),info)==Error::Ok);CHECK(info.length==19);
}
void faultsAndRecovery() {
    Fixture f;const uint8_t bytes[]{1,2,3};
    CHECK(f.chip.startReceive(1000)==Error::Ok);f.port.receive({1,2,3},false);f.chip.process();
    CHECK(f.chip.getEvent().error==Error::Crc);CHECK(f.chip.getState()==State::Idle);
    CHECK(f.chip.startReceive(1000)==Error::Ok);f.port.receive({1,2});f.port.rx[0]=120;f.chip.process();
    CHECK(f.chip.getEvent().error==Error::MalformedPacket);
    CHECK(f.chip.startFifoFaultTest(FifoFault::TxUnderflow,1000)==Error::Ok);f.chip.process();
    CHECK(f.chip.getEvent().error==Error::TxUnderflow);CHECK(f.port.tx.empty());
    CHECK(f.chip.startTransmit(bytes,sizeof(bytes),1000)==Error::Ok);
    f.port.finishTx();f.chip.process();CHECK(f.chip.getEvent().kind==EventKind::Transmitted);
    CHECK(f.chip.startFifoFaultTest(FifoFault::RxOverflow,1000)==Error::Ok);
    CHECK(f.port.regs[reg::RFEND_CFG1]==0x3F);
    f.port.rx.resize(128);f.port.regs[reg::MARCSTATE]=17;f.chip.process();
    CHECK(f.chip.getEvent().error==Error::RxOverflow);
    CHECK(f.port.regs[reg::RFEND_CFG1]==0x0F);CHECK(f.port.rx.empty());
    CHECK(f.chip.startReceive(1000)==Error::Ok);f.port.receive({1,2,3});f.chip.process();
    CHECK(f.chip.getEvent().kind==EventKind::PacketReceived);
    PacketInfo info{};uint8_t got[3];CHECK(f.chip.readPacket(got,3,info)==Error::Ok);
    CHECK(f.chip.getStatistics().txUnderflows==1 && f.chip.getStatistics().rxOverflows==1);
    CHECK(f.chip.startReceive(10)==Error::Ok);f.port.delayUs(11000);f.chip.process();
    CHECK(f.chip.getEvent().error==Error::Timeout);
    f.port.us=uint64_t(0xFFFFFFFEu)*1000;
    CHECK(f.chip.startReceive(10)==Error::Ok);f.port.delayUs(11000);f.chip.process();
    CHECK(f.chip.getEvent().error==Error::Timeout);
    CHECK(f.chip.startReceive(1000)==Error::Ok);f.port.failOnce=true;f.chip.process();
    CHECK(f.chip.getEvent().error==Error::Spi);CHECK(!f.port.selected);
    CHECK(f.chip.startReceive(1000)==Error::Ok);f.port.broken=true;f.chip.process();
    CHECK(f.chip.getEvent().error==Error::RecoveryFailed);CHECK(f.chip.getState()==State::Fault);
    CHECK(!f.port.selected);
}
void sleepAndOwnership() {
    Fixture f;
    CHECK(f.chip.sleep()==Error::Ok);
    uint8_t value=0;const auto n=f.port.transactions;
    CHECK(f.chip.readRegister(reg::PARTNUMBER,value)==Error::Busy);CHECK(f.port.transactions==n);
    f.port.regs[reg::XOSC1]=0;CHECK(f.chip.wake()==Error::Ok);CHECK(f.port.regs[reg::XOSC1]==7);
    CHECK(f.chip.writeRegister(reg::SYNC0,0x55)==Error::Ok);
    CHECK(f.chip.startReceive(1000)==Error::NotConfigured);
    CHECK(f.chip.applyProfile(profiles::studio1k2)==Error::Ok);
    CHECK(f.chip.configurePacket(f.packet)==Error::Ok);
    f.packet.rearmAfterRead=true;CHECK(f.chip.configurePacket(f.packet)==Error::Ok);
    CHECK(f.chip.startReceive(1000)==Error::Ok);f.port.receive({1});f.chip.process();
    uint8_t data[1];PacketInfo info;CHECK(f.chip.readPacket(data,1,info)==Error::Ok);
    CHECK(f.chip.getState()==State::Receiving);CHECK(f.chip.cancel()==Error::Ok);
    f.port.notReady=true;CHECK(f.chip.begin()==Error::Timeout);CHECK(!f.port.selected);
    f.port.notReady=false;f.port.part=0x48;CHECK(f.chip.begin()==Error::WrongPart);
}
void userProfileAndCalibration() {
    Fixture f;
    CHECK(f.chip.applyProfile(profiles::user)==Error::Ok);
    for(const auto& v:profiles::userRegisters) CHECK(f.port.regs[v.address]==v.value);
    CHECK(f.port.regs[reg::FREQ2]==0x56 && f.port.regs[reg::FREQ1]==0xEC && f.port.regs[reg::FREQ0]==0x28);
    CHECK(f.port.regs[reg::PA_CFG2]==0x66);
    CHECK(f.chip.configurePacket(f.packet)==Error::Ok);
    CHECK((f.port.regs[reg::SETTLING_CFG]&0x18)==0);
    const auto original=f.port.regs[reg::FS_CAL2];
    CHECK(f.chip.calibrate()==Error::Ok);CHECK(f.port.calibrations==2);
    CHECK(f.port.regs[reg::FS_CAL2]==original);
    CHECK(f.port.regs[reg::FS_VCO2]==30 && f.port.regs[reg::FS_VCO4]==0xA1 && f.port.regs[reg::FS_CHP]==0x21);
    f.port.midWins=true;
    CHECK(f.chip.calibrate()==Error::Ok);CHECK(f.port.calibrations==4);
    CHECK(f.port.regs[reg::FS_VCO2]==20 && f.port.regs[reg::FS_VCO4]==0xB2 && f.port.regs[reg::FS_CHP]==0x22);
    f.port.stuckCalibration=true;
    CHECK(f.chip.calibrate()==Error::Timeout);CHECK(f.chip.getState()==State::Fault);
    CHECK(f.port.regs[reg::FS_CAL2]==original);
}
void temperatureSensing() {
    Fixture f;
    constexpr uint16_t addresses[]{reg::IOCFG1,reg::ATEST,reg::ATEST_MODE,reg::GBIAS1};
    uint8_t saved[4];for(size_t i=0;i<4;++i) saved[i]=f.port.regs[addresses[i]];
    auto restored=[&]() {for(size_t i=0;i<4;++i) CHECK(f.port.regs[addresses[i]]==saved[i]);CHECK(!f.port.selected);};
    TemperatureReading reading{};
    CHECK(f.chip.readTemperatureCelsius(reading)==Error::Ok);
    CHECK(std::fabs(reading.celsius-25)<0.01 && !reading.calibrated);restored();
    TemperatureCalibration calibration{20.0f,780.0f,2.5f,true};
    f.port.temperatureMv=805;
    CHECK(f.chip.readTemperatureCelsius(reading,calibration)==Error::Ok);
    CHECK(std::fabs(reading.celsius-30)<0.01 && reading.calibrated);restored();
    f.port.temperatureMv=705;
    CHECK(f.chip.readTemperatureCelsius(reading,calibration)==Error::Ok);
    CHECK(std::fabs(reading.celsius+10)<0.01);restored();
    calibration.millivoltsPerCelsius=0;
    CHECK(f.chip.readTemperatureCelsius(reading,calibration)==Error::InvalidArgument);
    f.port.temperatureMv=3300;
    CHECK(f.chip.readTemperatureCelsius(reading)==Error::InvalidTemperature);restored();
    f.port.adcResult=AnalogResult::Failed;
    CHECK(f.chip.readTemperatureCelsius(reading)==Error::Adc);restored();
    f.port.adcResult=AnalogResult::Ok;f.port.temperatureMv=794.78f;
    f.port.adcPresent=false;const auto n=f.port.transactions;
    CHECK(f.chip.readTemperatureCelsius(reading)==Error::Unsupported);CHECK(f.port.transactions==n);
    f.port.adcPresent=true;
    for(const auto address:addresses) {
        f.port.failWriteAddress=address;
        CHECK(f.chip.readTemperatureCelsius(reading)==Error::Spi);restored();
    }
    CHECK(f.chip.startReceive(1000)==Error::Ok);
    CHECK(f.chip.readTemperatureCelsius(reading)==Error::Busy);
    f.port.receive({1,2,3});f.chip.process();f.chip.getEvent();
    CHECK(f.chip.readTemperatureCelsius(reading)==Error::Busy);
    PacketInfo info{};uint8_t packet[3];CHECK(f.chip.readPacket(packet,3,info)==Error::Ok);
    CHECK(f.chip.readTemperatureCelsius(reading)==Error::Ok);restored();
    CHECK(f.chip.startTransmit(packet,3,1000)==Error::Ok);
    CHECK(f.chip.readTemperatureCelsius(reading)==Error::Busy);
    f.port.finishTx();f.chip.process();f.chip.getEvent();
    CHECK(f.chip.sleep()==Error::Ok);CHECK(f.chip.readTemperatureCelsius(reading)==Error::Busy);
    CHECK(f.chip.wake()==Error::Ok);restored();
    f.port.breakRestoration=true;
    CHECK(f.chip.readTemperatureCelsius(reading)==Error::RecoveryFailed);
    CHECK(f.chip.getState()==State::Fault);
    CHECK(f.chip.startReceive(1000)==Error::NotConfigured);
    f.port.breakRestoration=false;
    CHECK(f.chip.reset()==Error::Ok);
    CHECK(f.chip.applyProfile(profiles::studio1k2)==Error::Ok);
    CHECK(f.chip.configurePacket(f.packet)==Error::Ok);
    CHECK(f.chip.startTransmit(packet,3,1000)==Error::Ok);
    f.port.finishTx();f.chip.process();CHECK(f.chip.getEvent().kind==EventKind::Transmitted);
}
void streams() {
    Fixture f;
    auto& c=f.chip;
    auto& p=f.port;
    CHECK(profiles::loadFx25(c,f.packet)==Error::Ok);
    CHECK((p.regs[reg::MODCFG_DEV_E]&0x38)==8);
    const uint32_t frequency=(uint32_t(p.regs[reg::FREQ2])<<16) |
        (uint32_t(p.regs[reg::FREQ1])<<8) | p.regs[reg::FREQ0];
    CHECK(std::abs(frequency*40000000.0/(4*65536)-869225000)<80);
    const uint32_t mantissa=(uint32_t(p.regs[reg::SYMBOL_RATE2]&15)<<16) |
        (uint32_t(p.regs[reg::SYMBOL_RATE1])<<8) | p.regs[reg::SYMBOL_RATE0];
    CHECK(std::abs(std::ldexp((1048576.0+mantissa)*40000000,
        (p.regs[reg::SYMBOL_RATE2]>>4)-39)-9600)<0.01);
    CHECK(std::abs(std::ldexp((256.0+p.regs[reg::DEVIATION_M])*40000000,
        (p.regs[reg::MODCFG_DEV_E]&7)-24)-4800)<10);
    const auto original=p.regs;
    CHECK(c.startStreamReceive()==Error::Ok);
    CHECK(p.regs[reg::PKT_CFG0]==0x40 && !(p.regs[reg::SYNC_CFG0]&0x1C));
    uint8_t buf[32];size_t count=0;
    for(unsigned i=0;i<300;++i) {
        p.rx.push_back(uint8_t(i));
        CHECK(c.readStream(buf,sizeof(buf),count)==Error::Ok);
        if(i) CHECK(count==1 && buf[0]==uint8_t(i-1));
    }
    CHECK(c.cancel()==Error::Ok);
    for(auto addr:{reg::AGC_CFG1,reg::SYNC_CFG0,reg::PKT_CFG0,reg::PKT_CFG1})
        CHECK(p.regs[addr]==original[addr]);
    CHECK(c.startStreamReceive()==Error::Ok);
    p.regs[reg::MARCSTATE]=17;
    CHECK(c.readStream(buf,sizeof(buf),count)==Error::RxOverflow);
    CHECK(c.getEvent().error==Error::RxOverflow);
    uint8_t data[513];
    for(size_t i=0;i<sizeof(data);++i) data[i]=uint8_t(i*73);
    CHECK(c.startStreamTransmit(data,513,1000)==Error::InvalidArgument);
    for(size_t n:{1,128,132,255,256,291,512}) {
        CHECK(c.startStreamTransmit(data,n,2000)==Error::Ok);
        CHECK(c.startStreamTransmit(data,n,2000)==Error::Busy);
        CHECK(p.regs[reg::PKT_LEN]==uint8_t(n));
        CHECK(p.regs[reg::PKT_CFG0]==(n>255?0x40:0));
        CHECK(!p.regs[reg::PREAMBLE_CFG1] && !(p.regs[reg::SYNC_CFG0]&0x1C));
        CHECK(!p.regs[reg::PKT_CFG1]);
        for(size_t i=0;i<n;++i) {
            CHECK(!p.tx.empty() && p.tx.size()<=128 && p.tx.front()==data[i]);
            p.tx.erase(p.tx.begin());
            if(!p.regs[reg::PKT_CFG0] && uint8_t(i+1)==p.regs[reg::PKT_LEN]) {
                CHECK(i+1==n);
                p.finishTx();
            }
            if(i%13==0 || i+1==n) c.process();
        }
        CHECK(c.getEvent().kind==EventKind::Transmitted);
        for(auto a:{reg::PKT_CFG0,reg::PKT_CFG1,reg::PKT_LEN,reg::SYNC_CFG0,reg::PREAMBLE_CFG1})
            CHECK(p.regs[a]==original[a]);
    }
    CHECK(c.startStreamTransmit(data,291,1000)==Error::Ok);
    CHECK(c.cancel()==Error::Ok && p.regs[reg::PKT_CFG0]==0x20);
    CHECK(c.startStreamTransmit(data,291,1000)==Error::Ok);
    p.finishTx();c.process();
    CHECK(c.getEvent().error==Error::TxUnderflow);
    CHECK(c.startStreamTransmit(data,291,1000)==Error::Ok);
    p.tx.resize(60);p.failWriteAddress=reg::PKT_CFG0;c.process();
    CHECK(c.getEvent().error==Error::Spi);
    CHECK(c.startStreamTransmit(data,291,10)==Error::Ok);
    p.us+=11000;c.process();
    CHECK(c.getEvent().error==Error::Timeout);
    CHECK(c.startTransmit(data,3,1000)==Error::Ok && p.tx[0]==3);
}

int main() {
    streams();
    protocolAndConfig();packetTxRx();faultsAndRecovery();sleepAndOwnership();userProfileAndCalibration();
    temperatureSensing();
    std::puts("PASS: configuration, SPI framing, packet bounds, CRC, FIFO recovery, deadlines, sleep, ownership");
}
