#include "crypto.h"
#include "util.h"
#include <argon2.h>
#include <cstring>

namespace grogar {
namespace detail {
namespace {

// SHA-256 (FIPS 180-4). Проверен тестовыми векторами в test_auth.
struct Sha256 {
    std::uint32_t h[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                          0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    std::uint8_t buf[64] = {};
    std::size_t bufLen = 0;
    std::uint64_t total = 0;

    static std::uint32_t rotr(std::uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

    void block(const std::uint8_t* p) {
        static const std::uint32_t K[64] = {
            0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
            0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
            0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
            0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
            0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
            0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
            0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
            0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u};
        std::uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = (std::uint32_t(p[i*4]) << 24) | (std::uint32_t(p[i*4+1]) << 16) |
                   (std::uint32_t(p[i*4+2]) << 8) | std::uint32_t(p[i*4+3]);
        for (int i = 16; i < 64; ++i) {
            std::uint32_t s0 = rotr(w[i-15],7) ^ rotr(w[i-15],18) ^ (w[i-15] >> 3);
            std::uint32_t s1 = rotr(w[i-2],17) ^ rotr(w[i-2],19) ^ (w[i-2] >> 10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        std::uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],x=h[7];
        for (int i = 0; i < 64; ++i) {
            std::uint32_t S1 = rotr(e,6) ^ rotr(e,11) ^ rotr(e,25);
            std::uint32_t ch = (e & f) ^ (~e & g);
            std::uint32_t t1 = x + S1 + ch + K[i] + w[i];
            std::uint32_t S0 = rotr(a,2) ^ rotr(a,13) ^ rotr(a,22);
            std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            std::uint32_t t2 = S0 + maj;
            x=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
        }
        h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=x;
    }

    void update(const std::uint8_t* p, std::size_t n) {
        total += n;
        while (n > 0) {
            std::size_t take = 64 - bufLen;
            if (take > n) take = n;
            std::memcpy(buf + bufLen, p, take);
            bufLen += take; p += take; n -= take;
            if (bufLen == 64) { block(buf); bufLen = 0; }
        }
    }

    std::string hex() {
        std::uint64_t bits = total * 8;
        std::uint8_t pad = 0x80;
        update(&pad, 1);
        std::uint8_t zero = 0;
        while (bufLen != 56) update(&zero, 1);
        std::uint8_t lenb[8];
        for (int i = 0; i < 8; ++i) lenb[i] = std::uint8_t(bits >> (56 - 8*i));
        // update увеличит total, но длина уже зафиксирована в bits — корректно.
        update(lenb, 8);
        static const char* hx = "0123456789abcdef";
        std::string out;
        out.reserve(64);
        for (int i = 0; i < 8; ++i)
            for (int j = 3; j >= 0; --j) {
                std::uint8_t b = std::uint8_t(h[i] >> (8*j));
                out.push_back(hx[b >> 4]); out.push_back(hx[b & 0xF]);
            }
        return out;
    }
};

} // namespace

std::string sha256Hex(std::string_view data) {
    Sha256 s;
    s.update(reinterpret_cast<const std::uint8_t*>(data.data()), data.size());
    return s.hex();
}

// Argon2id: m=64 MiB, t=3, p=1 (спека §6). Соль 16 байт, хеш 32 байта.
Result<std::string> hashPassword(std::string_view pw) {
    auto salt = randomBytes(16);
    if (!salt.ok()) return std::move(salt).error();
    const std::uint32_t t = 3, m = 65536, p = 1;
    const std::size_t hashLen = 32;
    std::size_t encLen = argon2_encodedlen(t, m, p, 16, hashLen, Argon2_id);
    std::string enc(encLen, '\0');
    int rc = argon2id_hash_encoded(t, m, p, pw.data(), pw.size(),
                                   salt.value().data(), 16, hashLen,
                                   &enc[0], enc.size());
    if (rc != ARGON2_OK)
        return makeError(ErrorCode::Internal,
                         std::string("argon2: ") + argon2_error_message(rc));
    enc.resize(std::strlen(enc.c_str()));
    return enc;
}

Result<bool> verifyPassword(std::string_view pw, std::string_view encoded) {
    std::string z(encoded);
    int rc = argon2id_verify(z.c_str(), pw.data(), pw.size());
    if (rc == ARGON2_OK) return true;
    if (rc == ARGON2_VERIFY_MISMATCH) return false;
    return makeError(ErrorCode::Internal,
                     std::string("argon2: ") + argon2_error_message(rc));
}

} // namespace detail
} // namespace grogar