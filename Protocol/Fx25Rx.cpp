#include "Fx25Rx.hpp"
#include <cstring>

namespace fx25 {
namespace {
struct Field {
    uint8_t exp[510]{},log[256]{};
    constexpr Field() {
        unsigned v=1;
        for(int i=0;i<255;++i) {
            exp[i]=uint8_t(v);
            exp[i+255]=uint8_t(v);
            log[v]=uint8_t(i);
            v<<=1;
            if(v&256) v^=0x11D;
        }
    }
    uint8_t mul(uint8_t a,uint8_t b) const {
        return a && b ? exp[log[a]+log[b]] : 0;
    }
    uint8_t inverse(uint8_t a) const {return exp[255-log[a]];}
};
#if __GNUC__ < 7
const Field gf; // Older MinGW has a constexpr array evaluation bug.
#else
constexpr Field gf{};
#endif

bool syndromes(const uint8_t* w,uint8_t* s) {
    bool dirty=false;
    for(int i=0;i<32;++i) {
        uint8_t v=0;
        for(int j=0;j<255;++j) v=gf.mul(v,gf.exp[i+1])^w[j];
        s[i]=v;
        dirty|=v!=0;
    }
    return dirty;
}

// Same roots, ordering and shortening as the GNU Radio decoder.
int correct(uint8_t* w,unsigned k) {
    uint8_t s[32];
    if(!syndromes(w,s)) return 0;
    // Berlekamp-Massey locator, coefficients in ascending order.
    uint8_t c[33]{1},b[33]{1},last=1;
    int degree=0,gap=1;
    for(int n=0;n<32;++n,++gap) {
        uint8_t d=s[n];
        for(int j=1;j<=degree;++j) d^=gf.mul(c[j],s[n-j]);
        if(!d) continue;
        uint8_t old[33];
        std::memcpy(old,c,sizeof(c));
        const auto scale=gf.mul(d,gf.inverse(last));
        for(int j=gap;j<=32;++j) c[j]^=gf.mul(scale,b[j-gap]);
        if(2*degree<=n) {
            degree=n+1-degree;
            if(degree>16) return -1;
            std::memcpy(b,old,sizeof(b));
            last=d;
            gap=0;
        }
    }
    // Chien search. Reject roots inside Tag 07 virtual zeros.
    unsigned pos[16],roots=0;
    for(unsigned i=0;i<255;++i) {
        uint8_t v=c[degree];
        for(int j=degree-1;j>=0;--j) v=gf.mul(v,gf.exp[i+1])^c[j];
        if(v) continue;
        if(roots>=16 || (i>=k && i<223)) return -1;
        pos[roots++]=i;
    }
    if(!degree || roots!=unsigned(degree)) return -1;
    // Solve the first degree syndrome equations for error magnitudes.
    uint8_t a[16][17]{};
    for(int i=0;i<degree;++i) {
        for(int j=0;j<degree;++j) a[i][j]=gf.exp[((254-pos[j])*(i+1))%255];
        a[i][degree]=s[i];
    }
    for(int j=0;j<degree;++j) {
        // Leading Vandermonde minors are nonsingular for distinct positions.
        if(!a[j][j]) return -1;
        auto inv=gf.inverse(a[j][j]);
        for(int i=j;i<=degree;++i) a[j][i]=gf.mul(a[j][i],inv);
        for(int r=0;r<degree;++r) if(r!=j) {
            auto f=a[r][j];
            for(int i=j;i<=degree;++i) a[r][i]^=gf.mul(f,a[j][i]);
        }
    }
    for(int i=0;i<degree;++i) w[pos[i]]^=a[i][degree];
    return syndromes(w,s)?-1:degree;
}
}

Result Decoder::push(bool level) {
    const bool bit=level==previous;
    previous=level;
    if(!k) {
        shift=(shift>>1)|(uint64_t(bit)<<63);
        if(seen<64 && ++seen<64) return Result::None;
        const int d7=__builtin_popcountll(shift^0x1EB7B9CDBC09C00EULL);
        const int d5=__builtin_popcountll(shift^0x6E260B1AC5835FAEULL);
        if(d7>8 && d5>8) return Result::None;
        tag=d7<d5?7:5;
        distance=uint8_t(d7<d5?d7:d5);
        k=tag==7?64:223;
        count=seen=shift=0;
        length=corrected=0;
        std::memset(word,0,sizeof(word));
        return Result::Tag;
    }
    unsigned index=count/8;
    if(index>=k) index+=223-k;
    if(bit) word[index]|=uint8_t(1u<<(count%8));
    if(++count<8*(k+32)) return Result::None;
    auto result=decode();
    k=0;
    return result;
}

Result Decoder::decode() {
    int n=correct(word,k);
    if(n<0) return Result::RsFail;
    corrected=uint8_t(n);
    if(word[0]!=0x7E) return Result::HdlcFail;
    auto bit=[this](unsigned i){return (word[i/8]>>(i%8))&1;};
    unsigned end=8;
    uint8_t window=0;
    for(;end<8*k;++end) {
        window=uint8_t((window>>1)|(bit(end)<<7));
        if(end>=15 && window==0x7E) break;
    }
    if(end==8*k) return Result::HdlcFail;
    unsigned ones=0,bits=0;
    std::memset(frame,0,sizeof(frame));
    for(unsigned i=8;i<end-7;++i) {
        const auto v=bit(i);
        if(ones==5) {
            if(v) return Result::HdlcFail;
            ones=0;
            continue;
        }
        ones=v?ones+1:0;
        frame[bits/8]|=uint8_t(v<<(bits%8));
        ++bits;
    }
    if(ones==5 || bits%8 || bits<18*8) return Result::HdlcFail;
    uint16_t crc=0xFFFF;
    for(unsigned i=0;i<bits/8;++i) {
        crc^=frame[i];
        for(int j=0;j<8;++j) crc=uint16_t((crc>>1)^((crc&1)?0x8408:0));
    }
    if(crc!=0xF0B8) return Result::FcsFail;
    length=bits/8-2;
    return Result::Frame;
}
}
