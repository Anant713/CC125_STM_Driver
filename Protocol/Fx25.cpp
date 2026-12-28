#include "Fx25.hpp"

namespace fx25 {
namespace {
constexpr uint8_t multiply(uint8_t a, uint8_t b) {
    uint8_t product=0;
    while(b) {
        if(b&1) product^=a;
        a=uint8_t((a<<1)^((a&0x80)?0x11D:0));
        b>>=1;
    }
    return product;
}

struct Generator {
    uint8_t coeff[33]{1};
    constexpr Generator() {
        uint8_t root=1;
        for(int i=1;i<=32;++i) {
            root=multiply(root,2);
            for(int j=i;j>0;--j) coeff[j]^=multiply(coeff[j-1],root);
        }
    }
};
constexpr Generator generator{};

// RS(255,223), with virtual zeros AFTER the transmitted data for Tag 07.
void parity(const uint8_t* data, uint8_t* check) {
    for(unsigned i=0;i<223;++i) {
        const uint8_t feedback=data[i]^check[0];
        for(int j=0;j<32;++j)
            check[j]=uint8_t((j==31?0:check[j+1])^multiply(feedback,generator.coeff[j+1]));
    }
}

struct Hdlc {
    uint8_t data[223]{};
    size_t count=0;
    unsigned ones=0;
    uint16_t crc=0xFFFF;

    void bit(unsigned value) {
        if(count<sizeof(data)*8 && (value&1)) data[count/8]|=uint8_t(1u<<(count%8));
        ++count;
    }
    void flag() {
        for(unsigned i=0;i<8;++i) bit(0x7E>>i);
    }
    void octet(uint8_t v) {
        for(unsigned i=0;i<8;++i) {
            const unsigned b=(v>>i)&1;
            bit(b);
            ones=b?ones+1:0;
            if(ones==5) {bit(0);ones=0;}
        }
    }
    void body(uint8_t v) {
        crc^=v;
        for(int i=0;i<8;++i) crc=uint16_t((crc>>1)^((crc&1)?0x8408:0));
        octet(v);
    }
    void address(const char* call, uint8_t ssid) {
        for(int i=0;i<6;++i) body(uint8_t(call[i]<<1));
        body(ssid);
    }
};

// AX.25 bits leave each input octet LSB first. Pack the resulting NRZI
// levels MSB first for the radio, preserving state across all boundaries.
struct Serializer {
    Burst& out;
    unsigned level=0;
    void emit(uint8_t v) {
        uint8_t packed=0;
        for(int i=0;i<8;++i) {
            if(!(v&(1<<i))) level^=1;
            packed=uint8_t((packed<<1)|level);
        }
        out.bytes[out.length++]=packed;
    }
};
}

bool encode(uint8_t tag,const uint8_t* payload,size_t length,Burst& result) {
    result.length=0;
    const size_t k=tag==7?64:223;
    if((tag!=5 && tag!=7) || (!payload && length) || length>k-20) return false;
    Hdlc h;
    h.flag();
    h.address("GROUND",0xE0);
    h.address("NAVIKA",0x61);
    h.body(0x03);
    h.body(0xF0);
    for(size_t i=0;i<length;++i) h.body(payload[i]);
    const uint16_t fcs=uint16_t(~h.crc);
    h.octet(uint8_t(fcs));
    h.octet(uint8_t(fcs>>8));
    h.flag();
    if(h.count>8*k) return false;
    // Pad at bit granularity. Never write into the virtual zero region.
    for(unsigned i=0;h.count<8*k;++i) h.bit(0x7E>>(i%8));
    uint8_t check[32]{};
    parity(h.data,check);
    Serializer wire{result};
    for(int i=0;i<24;++i) wire.emit(0x7E);
    const uint64_t correlation=tag==7?0x1EB7B9CDBC09C00EULL:0x6E260B1AC5835FAEULL;
    for(int i=0;i<8;++i) wire.emit(uint8_t(correlation>>(8*i)));
    for(size_t i=0;i<k;++i) wire.emit(h.data[i]);
    for(auto v:check) wire.emit(v);
    for(int i=0;i<4;++i) wire.emit(0x7E);
    return true;
}
}
