#include "radio_app.h"
#include "Fx25.hpp"
#include "Fx25Rx.hpp"
#include "Profiles/Fx25_9600.hpp"
#include "Cc1125.hpp"
#include "Registers.hpp"
#include "Profiles/Studio1k2.hpp"
#include "Profiles/Studio50k.hpp"
#include "Profiles/UserProfile.hpp"
#include "Stm32RadioPort.hpp"
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" UART_HandleTypeDef huart2;
namespace {
uint8_t uartByte=0;
uint8_t uartRing[512]{};
volatile uint16_t uartHead=0,uartTail=0;
volatile bool uartOverflow=false;
radio::Stm32RadioPort port(false); // RESET_N not assumed connected
radio::Cc1125 chip(port);
radio::PacketConfig packet;
fx25::Burst burst;
bool fxProfile=false,fxActive=false;
fx25::Decoder decoder;
uint32_t rxBytes=0,tags=0,rsFails=0,badFrames=0,frames=0;
enum class Mode { Idle, FxRx, Rx, Burst, Ping, Pong };
Mode mode=Mode::Idle;
char line[300]{};
size_t lineLength=0;
bool discardLine=false;
uint8_t sent[radio::Cc1125::MaxPayload]{};
size_t sentLength=0;
uint32_t remaining=0,sequence=0,nextAction=0,lastPoll=0;
bool waitingReply=false;
uint32_t acknowledged=0,replyTimeouts=0,unexpectedReplies=0;
uint32_t replyStarted=0;

void log(const char* format,...) {
    char buffer[384];va_list args;va_start(args,format);
    const int n=vsnprintf(buffer,sizeof(buffer),format,args);va_end(args);
    if(n>0) HAL_UART_Transmit(&huart2,reinterpret_cast<uint8_t*>(buffer),
        uint16_t(n<int(sizeof(buffer))?n:sizeof(buffer)-1),200);
}
void status(const char* action,radio::Error e) {log("%s: %s\r\n",action,radio::errorName(e));}
void packetLog(const char* label,const uint8_t* data,size_t length) {
    // Bounded formatting; even maximum payload fits.
    char hex[radio::Cc1125::MaxPayload*2+1]{};
    const char digits[]="0123456789ABCDEF";
    for(size_t i=0;i<length;++i) {hex[2*i]=digits[data[i]>>4];hex[2*i+1]=digits[data[i]&15];}
    log("%s len=%u HEX=%s\r\n",label,unsigned(length),hex);
}
radio::Error loadProfile(const radio::Profile& p) {
    fxProfile=false;
    mode=Mode::Idle;waitingReply=false;
    auto e=chip.reset();
    if(e==radio::Error::Ok) e=chip.applyProfile(p);
    packet=radio::PacketConfig{};packet.preambleBytes=3;
    if(e==radio::Error::Ok) e=chip.configurePacket(packet);
    if(e==radio::Error::Ok) e=chip.calibrate();
    return e;
}
void help() {
    log("fxrx (continuous FX.25 RX after profile fx25) | stop | status\r\n");
    log("profile fx25 | fxsend <07|05> <ASCII> | fxdump <07|05> <ASCII>\r\n");
    log("Commands (newline terminated):\r\n"
        "help | init | status | temp | rx | stop | tx <hex payload> | send19\r\n"
        "freq <Hz> | modem <bps> <deviationHz> <bandwidthHz> | power <0..63>\r\n"
        "preamble <bytes> | sync <hex32> | whitening <0|1> | crc <0|1|2>\r\n"
        "length <variable|fixed> <1..120> | address <0..3> <0..255>\r\n"
        "profile <user|1k2|50k> | sleep | wake | burst <count> | ping <count> | pong\r\n"
        "faulttx | faultrx (require CC1125_ENABLE_FAULT_TESTS build option)\r\n");
}
void sendPayload(const uint8_t* data,size_t size) {
    const auto e=chip.startTransmit(data,size,5000);
    if(e==radio::Error::Ok) {
        std::memcpy(sent,data,size);sentLength=size;packetLog("TX queued",sent,sentLength);
    } else status("TX",e);
}
int hexNibble(char c) {
    if(c>='0' && c<='9') return c-'0';
    if(c>='a' && c<='f') return c-'a'+10;
    if(c>='A' && c<='F') return c-'A'+10;
    return -1;
}
bool number(const char* text,uint32_t& value,int base=10) {
    if(!text || !*text || *text=='-') return false;
    char* end=nullptr;
    const auto n=std::strtoull(text,&end,base);
    if(*end || n>0xFFFFFFFFULL) return false;
    value=uint32_t(n);return true;
}
void command(char* text) {
    char* name=std::strtok(text," \t");if(!name) return;
    char* a=std::strtok(nullptr," \t");char* b=std::strtok(nullptr," \t");
    char* c=std::strtok(nullptr," \t");char* extra=std::strtok(nullptr," \t");
    if(extra) {log("Too many arguments\r\n");return;}
    if(!std::strcmp(name,"help")) {help();return;}
    if(!std::strcmp(name,"fxrx")) {
        if(a || !fxProfile || mode!=Mode::Idle) {
            log("Use stop, profile fx25, then fxrx without arguments\r\n");return;
        }
        auto e=chip.startStreamReceive();
        if(e==radio::Error::Ok) {
            decoder={};
            rxBytes=tags=rsFails=badFrames=frames=0;
            mode=Mode::FxRx;
        }
        status("FX.25 RX",e);
        return;
    }
    if(!std::strcmp(name,"fxsend") || !std::strcmp(name,"fxdump")) {
        if(!a || !b || c || (std::strcmp(a,"07") && std::strcmp(a,"05"))) {
            log("Use %s 07|05 <ASCII without spaces>\r\n",name);return;
        }
        if(!fx25::encode(uint8_t(a[1]-'0'),reinterpret_cast<const uint8_t*>(b),std::strlen(b),burst)) {
            log("Stuffed frame too long for Tag %s\r\n",a);return;
        }
        if(!std::strcmp(name,"fxdump")) {
            log("FX.25 Tag %s FIFO bytes in order\r\n",a);
            for(size_t i=0;i<burst.length;i+=64)
                packetLog("FIFO",burst.bytes+i,burst.length-i<64?burst.length-i:64);
            return;
        }
        if(!fxProfile || mode!=Mode::Idle) {log("Stop radio and select profile fx25 first\r\n");return;}
        const auto e=chip.startStreamTransmit(burst.bytes,burst.length,2000);
        fxActive=e==radio::Error::Ok;
        status("FX.25 TX queued",e);
        return;
    }
    if(!std::strcmp(name,"status")) {
        radio::Diagnostics d{};const auto e=chip.readDiagnostics(d);
        const auto& s=chip.getStatistics();
        log("state=%u MARC=%u TXFIFO=%u RXFIFO=%u status=%s\r\n",unsigned(chip.getState()),d.marcState,d.txBytes,d.rxBytes,radio::errorName(e));
        log("TX=%lu RX=%lu CRC=%lu timeout=%lu RXoverflow=%lu TXunderflow=%lu recoveries=%lu\r\n",
            (unsigned long)s.txPackets,(unsigned long)s.rxPackets,(unsigned long)s.crcErrors,
            (unsigned long)s.timeouts,(unsigned long)s.rxOverflows,(unsigned long)s.txUnderflows,(unsigned long)s.recoveries);
        if(mode==Mode::FxRx || rxBytes)
            log("FX RX bytes=%lu tags=%lu RSfail=%lu HDLCfail=%lu valid=%lu\r\n",
                (unsigned long)rxBytes,(unsigned long)tags,(unsigned long)rsFails,
                (unsigned long)badFrames,(unsigned long)frames);
        log("ping ACK=%lu replyTimeout=%lu unexpected=%lu\r\n",(unsigned long)acknowledged,
            (unsigned long)replyTimeouts,(unsigned long)unexpectedReplies);return;
    }
    if(!std::strcmp(name,"stop")) {mode=Mode::Idle;waitingReply=false;status("stop",chip.cancel());return;}
    if(!std::strcmp(name,"init")) {status("init",loadProfile(radio::profiles::user));return;}
    if(!std::strcmp(name,"profile")) {
        if(a && !std::strcmp(a,"fx25") && !b) {
            mode=Mode::Idle;waitingReply=false;
            packet=radio::PacketConfig{};
            const auto e=radio::profiles::loadFx25(chip,packet);
            fxProfile=e==radio::Error::Ok;
            status("FX.25 869225000 Hz 9600 bps dev 4800 Hz",e);
            return;
        }
        if(a && (!std::strcmp(a,"user") || !std::strcmp(a,"1k2") || !std::strcmp(a,"50k"))) {
            status("profile",loadProfile(!std::strcmp(a,"user")?radio::profiles::user:
                !std::strcmp(a,"1k2")?radio::profiles::studio1k2:radio::profiles::studio50k));
            log("Default carrier ~869224854 Hz; use freq to match Studio. Packet preamble=3.\r\n");
        } else log("Use profile user, profile 1k2, profile 50k or profile fx25\r\n");
        return;
    }
    if(!std::strcmp(name,"rx") || !std::strcmp(name,"pong")) {
        const auto e=chip.startReceive(10000);
        if(e==radio::Error::Ok) mode=!std::strcmp(name,"rx")?Mode::Rx:Mode::Pong;
        status(name,e);return;
    }
    if(!std::strcmp(name,"sleep")) {status(name,chip.sleep());return;}
    if(!std::strcmp(name,"temp")) {
        if(mode!=Mode::Idle) {log("Use stop before temp; GPIO1/SO must also connect to PA1 ADC input\r\n");return;}
        radio::TemperatureReading reading{};
        const auto e=chip.readTemperatureCelsius(reading);
        status("temp",e);
        if(e==radio::Error::Ok) {
            // Avoid requiring newlib floating-point printf support.
            const int centi=int(reading.celsius*100.0f+(reading.celsius>=0?0.5f:-0.5f));
            const unsigned magnitude=unsigned(centi<0?-centi:centi);
            const unsigned microvolts=unsigned(reading.millivolts*1000.0f+0.5f);
            log("CC1125 temperature=%s%u.%02u C voltage=%u.%03u mV (%s)\r\n",
                centi<0?"-":"",magnitude/100,magnitude%100,microvolts/1000,microvolts%1000,
                reading.calibrated?"calibrated":"typical estimate; not calibrated");
        }
        return;
    }
    if(!std::strcmp(name,"wake")) {status(name,chip.wake());return;}
    if(!std::strcmp(name,"faulttx") || !std::strcmp(name,"faultrx")) {
        const auto e=chip.startFifoFaultTest(!std::strcmp(name,"faulttx")?radio::FifoFault::TxUnderflow:radio::FifoFault::RxOverflow,10000);
        if(e==radio::Error::Ok) {mode=Mode::Idle;sentLength=0;}
        status(name,e);return;
    }
    if(!std::strcmp(name,"tx")) {
        uint8_t bytes[radio::Cc1125::MaxPayload]{};
        const size_t n=a?std::strlen(a):0;
        if(!n || n%2 || n>sizeof(bytes)*2 || b) {log("Use tx followed by 1..120 bytes of contiguous hex\r\n");return;}
        for(size_t i=0;i<n/2;++i) {
            const int h=hexNibble(a[2*i]),l=hexNibble(a[2*i+1]);
            if(h<0 || l<0) {log("Invalid hex\r\n");return;} bytes[i]=uint8_t(h*16+l);
        }
        sendPayload(bytes,n/2);return;
    }
    if(!std::strcmp(name,"send19")) {
        uint8_t bytes[19];for(uint8_t i=0;i<19;++i) bytes[i]=i;
        sendPayload(bytes,19);return;
    }
    uint32_t x=0,y=0,z=0;
    if(!number(a,x,!std::strcmp(name,"sync")?16:10)) {log("Missing/invalid argument; type help\r\n");return;}
    if(!std::strcmp(name,"burst") || !std::strcmp(name,"ping")) {
        if(!x || x>100000 || chip.getState()!=radio::State::Idle) {log("Stop radio first; count 1..100000\r\n");return;}
        mode=!std::strcmp(name,"burst")?Mode::Burst:Mode::Ping;remaining=x;sequence=0;
        waitingReply=false;acknowledged=replyTimeouts=unexpectedReplies=0;nextAction=HAL_GetTick();return;
    }
    if(!std::strcmp(name,"freq")) {
        const auto e=chip.setFrequencyHz(x,y);status(name,e);
        if(e==radio::Error::Ok) fxProfile=false;
        if(e==radio::Error::Ok) log("Actual carrier %lu Hz\r\n",(unsigned long)y);
        return;
    }
    if(!std::strcmp(name,"power")) {status(name,x<=63?chip.setTxPower(uint8_t(x)):radio::Error::InvalidArgument);return;}
    if(!std::strcmp(name,"modem")) {
        radio::ActualModemConfig actual{};
        const auto e=number(b,y)&&number(c,z)?chip.configureModem({x,y,z},actual):radio::Error::InvalidArgument;
        status(name,e);
        if(e==radio::Error::Ok) fxProfile=false;
        if(e==radio::Error::Ok) log("Actual bps=%lu dev=%lu Hz BW=%lu Hz; analog tuning remains profile-specific\r\n",
            (unsigned long)actual.bitRate,(unsigned long)actual.deviationHz,(unsigned long)actual.bandwidthHz);return;
    }
    auto candidate=packet;
    if(!std::strcmp(name,"preamble") && x<=30) candidate.preambleBytes=uint8_t(x);
    else if(!std::strcmp(name,"sync")) candidate.syncWord=x;
    else if(!std::strcmp(name,"whitening") && x<=1) candidate.whitening=bool(x);
    else if(!std::strcmp(name,"crc") && x<=2) candidate.crc=radio::CrcMode(x);
    else if(!std::strcmp(name,"address") && x<=3 && number(b,y) && y<=255) {candidate.addressMode=uint8_t(x);candidate.address=uint8_t(y);}
    else {log("Unknown command or invalid argument; type help\r\n");return;}
    const auto e=chip.configurePacket(candidate);status(name,e);if(e==radio::Error::Ok) packet=candidate;
}
// 'length' has a string first argument and is handled before numeric commands.
void pollFxRx() {
    uint8_t data[96];
    size_t count=0;
    if(chip.readStream(data,sizeof(data),count)!=radio::Error::Ok) {
        mode=Mode::Idle; // process the driver's error event in the main loop
        return;
    }
    rxBytes+=count;
    for(size_t i=0;i<count;++i) for(int j=7;j>=0;--j) {
        const auto result=decoder.push((data[i]>>j)&1);
        switch(result) {
        case fx25::Result::None:break;
        case fx25::Result::Tag:
            ++tags;
            log("FX.25 tag=%02u distance=%u/64\r\n",decoder.tag,decoder.distance);
            break;
        case fx25::Result::RsFail:
            ++rsFails;log("FX.25 RS FAIL\r\n");break;
        case fx25::Result::HdlcFail:
        case fx25::Result::FcsFail:
            ++badFrames;
            log("RS OK corrected=%u HDLC %s FAIL\r\n",decoder.corrected,
                result==fx25::Result::FcsFail?"FCS":"framing");
            break;
        case fx25::Result::Frame: {
            ++frames;
            // Pluto sends a two-address AX.25 UI frame with a 16-byte header.
            char info[224]{};
            for(size_t n=16;n<decoder.length;++n) {
                auto v=decoder.frame[n];
                info[n-16]=v>=32 && v<127?char(v):'.';
            }
            log("FX.25 tag=%02u RS OK corrected=%u HDLC FCS OK info=%s\r\n",
                decoder.tag,decoder.corrected,info);
            break;
        }
        }
    }
}

void dispatch(char* text) {
    if(mode==Mode::FxRx && std::strcmp(text,"stop") && std::strcmp(text,"status")) {
        log("FX RX active; use status or stop\r\n");return;
    }
    if(fxActive) {
        if(!std::strcmp(text,"stop")) {fxActive=false;status("stop",chip.cancel());}
        else log("FX busy\r\n");
        return;
    }
    if(std::strncmp(text,"length ",7)==0) {
        char kind[12]{},tail=0;unsigned n=0;
        if(std::sscanf(text+7,"%11s %u %c",kind,&n,&tail)!=2 || !n || n>120 ||
           (std::strcmp(kind,"fixed") && std::strcmp(kind,"variable"))) {log("Use length fixed|variable 1..120\r\n");return;}
        auto candidate=packet;candidate.lengthMode=!std::strcmp(kind,"fixed")?radio::LengthMode::Fixed:radio::LengthMode::Variable;
        candidate.maxPayload=uint8_t(n);auto e=chip.configurePacket(candidate);
        status("length",e);if(e==radio::Error::Ok) packet=candidate;
    } else command(text);
}
}
extern "C" void radio_app_init(void) {
    radio_board_init();
    HAL_NVIC_SetPriority(USART2_IRQn,6,0);HAL_NVIC_EnableIRQ(USART2_IRQn);
    HAL_UART_Receive_IT(&huart2,&uartByte,1);
    log("\r\nCC1125 F411RE packet console, 115200 8N1\r\n");
    status("init",loadProfile(radio::profiles::user));
    radio::Identity id{};const auto e=chip.readIdentity(id);
    log("part=%02X revision=%02X (%s)\r\n",id.part,id.revision,radio::errorName(e));
    log("Profile: Registers_SmartRF7.html; 1.2 kbps 2-GFSK, ~4 kHz deviation, 15.625 kHz BW, ~869224854 Hz\r\n"
        "Preamble=3, sync=930B51DE, variable length, CRC16, no whitening. No auto TX.\r\n");
    help();
}
extern "C" void radio_app_process(void) {
    // IRQ is a hint; polling ensures disconnected/missed GPIO edges cannot hang an operation.
    const auto now=HAL_GetTick();
    if(radio_take_irq_count() || uint32_t(now-lastPoll)>=1) {
        lastPoll=now;
        if(mode==Mode::FxRx) pollFxRx(); else chip.process();
    }
    const auto event=chip.getEvent();
    if(event.kind==radio::EventKind::Transmitted) {
        if(fxActive) {
            fxActive=false;
            log("FX.25 TX complete len=%u\r\n",unsigned(burst.length));
        } else packetLog("TX complete",sent,sentLength);
        HAL_GPIO_TogglePin(GPIOA,GPIO_PIN_5);
        if(mode==Mode::Ping) {
            waitingReply=true;replyStarted=HAL_GetTick();
            status("wait ACK",chip.startReceive(3000));
        }
        else if(mode==Mode::Pong) status("listen",chip.startReceive(10000));
        else if(mode==Mode::Burst) nextAction=HAL_GetTick()+500;
    } else if(event.kind==radio::EventKind::PacketReceived) {
        uint8_t bytes[radio::Cc1125::MaxPayload];radio::PacketInfo info{};
        const auto e=chip.readPacket(bytes,sizeof(bytes),info);
        if(e==radio::Error::Ok) {
            packetLog("RX",bytes,info.length);
            log("RSSI=%d dBm valid=%u LQI=%u CRC=%s\r\n",info.rssiDbm,info.rssiValid,info.lqi,
                info.crcChecked?(info.crcOk?"OK":"FAIL"):"disabled");
            if(mode==Mode::Pong) sendPayload(bytes,info.length);
            else if(mode==Mode::Ping && waitingReply) {
                if(info.length==sentLength && !std::memcmp(bytes,sent,sentLength)) {
                    ++acknowledged;waitingReply=false;nextAction=HAL_GetTick()+500;
                } else {
                    ++unexpectedReplies;
                    const uint32_t elapsed=HAL_GetTick()-replyStarted;
                    if(elapsed>=3000) {++replyTimeouts;waitingReply=false;nextAction=HAL_GetTick()+500;}
                    else status("wait ACK",chip.startReceive(3000-elapsed));
                }
            } else if(mode==Mode::Rx) status("listen",chip.startReceive(10000));
        } else status("read packet",e);
    } else if(event.kind==radio::EventKind::Error) {
        fxActive=false;
        status("radio error",event.error);
        if(mode==Mode::Ping && waitingReply) {++replyTimeouts;waitingReply=false;nextAction=HAL_GetTick()+500;}
        if(chip.getState()==radio::State::Fault) mode=Mode::Idle;
        else if(mode==Mode::Rx || mode==Mode::Pong) status("listen",chip.startReceive(10000));
    }
    if((mode==Mode::Burst || mode==Mode::Ping) && !waitingReply && chip.getState()==radio::State::Idle &&
       int32_t(HAL_GetTick()-nextAction)>=0) {
        if(!remaining) {mode=Mode::Idle;log("Run complete; type status for counters\r\n");}
        else {
            uint8_t bytes[19]{};bytes[0]=uint8_t(sequence>>24);bytes[1]=uint8_t(sequence>>16);
            bytes[2]=uint8_t(sequence>>8);bytes[3]=uint8_t(sequence);
            for(size_t i=4;i<sizeof(bytes);++i) bytes[i]=uint8_t(i);
            ++sequence;--remaining;sendPayload(bytes,sizeof(bytes));nextAction=HAL_GetTick()+500;
        }
    }
    if(uartOverflow) {uartOverflow=false;discardLine=true;}
    if(uartTail!=uartHead) {
        const uint8_t byte=uartRing[uartTail];uartTail=uint16_t((uartTail+1)%sizeof(uartRing));
        if(byte=='\r' || byte=='\n') {
            if(!discardLine && lineLength) {line[lineLength]=0;dispatch(line);}
            if(discardLine) log("Command too long, discarded\r\n");
            lineLength=0;discardLine=false;
        } else if(byte==8 || byte==127) {if(lineLength) --lineLength;}
        else if(byte>=32 && byte<127 && !discardLine) {
            if(lineLength+1<sizeof(line)) line[lineLength++]=char(byte);else discardLine=true;
        }
    }
}
extern "C" void HAL_UART_RxCpltCallback(UART_HandleTypeDef* uart) {
    if(uart->Instance!=USART2) return;
    const uint16_t next=uint16_t((uartHead+1)%sizeof(uartRing));
    if(next!=uartTail) {uartRing[uartHead]=uartByte;__DMB();uartHead=next;}
    else uartOverflow=true;
    HAL_UART_Receive_IT(uart,&uartByte,1);
}
extern "C" void HAL_UART_ErrorCallback(UART_HandleTypeDef* uart) {
    if(uart->Instance==USART2) {uartOverflow=true;HAL_UART_Receive_IT(uart,&uartByte,1);}
}
