#include "Fx25.hpp"
#include "Fx25Rx.hpp"
#include <cstdio>
#include <initializer_list>
#include <cstdlib>
#include <cstring>

#define CHECK(x) do { if(!(x)) {std::fprintf(stderr,"FAIL line %d: %s\\n",__LINE__,#x);std::exit(1);} } while(0)
unsigned nibble(char ch) {return ch<='9'?ch-'0':ch-'a'+10;}
uint8_t at(const char* s,size_t i) {return uint8_t(nibble(s[2*i])*16+nibble(s[2*i+1]));}

void verify(uint8_t tag,const char* payload,const char* expected) {
    uint8_t input[223]{};
    const auto length=std::strlen(payload)/2;
    for(size_t i=0;i<length;++i) input[i]=at(payload,i);
    fx25::Burst burst;
    CHECK(fx25::encode(tag,input,length,burst));
    for(unsigned errors:{0u,1u,16u,20u}) {
        fx25::Decoder rx;
        for(int i=0;i<5;++i) rx.push(i&1);
        unsigned tags=0,good=0,fail=0;
        for(size_t i=0;i<burst.length*8;++i) {
            // Flipping one level affects two adjacent bits in one RS symbol.
            bool invert=(i>=256 && (i-256)/8<errors && i%8==3);
            auto r=rx.push(bool(burst.bytes[i/8]&(128>>(i%8)))^invert);
            if(r==fx25::Result::Tag) {++tags;CHECK(rx.tag==tag);}
            if(r==fx25::Result::RsFail) ++fail;
            if(r==fx25::Result::Frame) {
                ++good;
                CHECK(rx.corrected==errors && rx.length==16+length);
                CHECK(!std::memcmp(rx.frame+16,input,length));
            }
        }
        CHECK(tags==1 && good==(errors<=16) && fail==(errors>16));
    }
    CHECK(2*burst.length==std::strlen(expected));
    for(size_t i=0;i<burst.length;++i) CHECK(burst.bytes[i]==at(expected,i));
}

int main() {
    // Original fx25_bench_tx_epy_block_2.py: wrap_bench(hdlc(HEADER + payload),tag)
    // then invert, differential encode from zero and pack MSB first.
    verify(7,
        "3037414243444546",
        "fefefefefefefefefefefefefefefefefefefefefefefefef557b57c77bc1cfafef49304cc84b4af"
        "7b2b7324e4d451d55f5de256d6296996e9d0fc808080808080808080808080808080808080808080"
        "80808080808080808080808080808080561538af54bf7a3841141cb189ca5b3e02ce8ecc44685289"
        "2263c5799a3c6c3701010101");
    verify(5,
        "3037414243444546",
        "fefefefefefefefefefefefefefefefefefefefefefefefef3f9d468c5caed0efef49304cc84b4af"
        "7b2b7324e4d451d55f5de256d6296996e9d0fc808080808080808080808080808080808080808080"
        "80808080808080808080808080808080808080808080808080808080808080808080808080808080"
        "80808080808080808080808080808080808080808080808080808080808080808080808080808080"
        "80808080808080808080808080808080808080808080808080808080808080808080808080808080"
        "80808080808080808080808080808080808080808080808080808080808080808080808080808080"
        "808080808080808080808080808080f946a1a1f0f0af3a10504925a020d3cef081e2fed31a2718d0"
        "e81177d2980c62fefefefe");
    verify(7,
        "ffffffffffffffffffffffffffffffff",
        "fefefefefefefefefefefefefefefefefefefefefefefefef557b57c77bc1cfafef49304cc84b4af"
        "7b2b7324e4d451d55f81f81f81f81f81f81f81f81f81f81f81f81f81c8d3bfbfbfbfbfbfbfbfbfbf"
        "bfbfbfbfbfbfbfbfbfbfbfbfbfbfbfbf5352bd38d8152eb8a75867110a80de3babd6cc7abd0ac278"
        "263490c6059b936afefefefe");
    verify(5,
        "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f2021222324252627"
        "28292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f404142434445464748494a4b4c4d4e4f"
        "505152535455565758595a5b5c5d5e5f606162636465666768696a6b6c6d6e6f7071727374757677"
        "78797a7b7c7d7e7f808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f"
        "a0a1a2a3a4a5a6a7a8a9aaabacadaeafb0b1b2b3b4b5b6b7b8b9babbbcbd",
        "fefefefefefefefefefefefefefefefefefefefefefefefef3f9d468c5caed0efef49304cc84b4af"
        "7b2b7324e4d451d55f55aad5d56a6aea154a4aca35758af5f55a5ada25659ae5e545bac5c57a7afa"
        "0556d696e9493689095926991946c686f9512e91114ece8ef15ede9ee1413e817e5535253ad2cd22"
        "c2d6c926c6d131213ed4cb24c4d333233cd7372738d0cf20c0951aed1d16e6eee114e4ece31718ef"
        "1f15e5ede21619ee1e141bec1c17ec0bf3f15454d42b6b94ebeb4bb4cbcb7474f40a522d92124dcd"
        "8df25ddd9de2423d8206d4eb34f4db1b3b04d313330cdce33cfd9474647b938c6383978867879070"
        "717e6fefefefefefefefefefefefef0d85657446ea72950b90bc0e83b5f7cbf4472c8c53d2982ece"
        "70b1c0b685f388fefefefe");
    fx25::Burst burst;
    uint8_t ones[224];
    std::memset(ones,255,sizeof(ones));
    CHECK(!fx25::encode(7,ones,42,burst));
    CHECK(!fx25::encode(5,ones,200,burst));
    CHECK(!fx25::encode(5,ones,224,burst));
    CHECK(!fx25::encode(6,ones,1,burst));
    CHECK(!fx25::encode(7,nullptr,1,burst));
    CHECK(burst.length==0);
}
