#include "core/crypto.h"

#include <cstring>
#include <fstream>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <wincrypt.h>
#endif

namespace bkvm {
namespace crypto {

namespace {

inline uint32_t Rotr32(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32u - n));
}

inline uint32_t LoadBe32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) |
           (uint32_t(p[2]) << 8)  | uint32_t(p[3]);
}

inline void StoreBe32(uint8_t* p, uint32_t v) {
    p[0] = uint8_t(v >> 24);
    p[1] = uint8_t(v >> 16);
    p[2] = uint8_t(v >> 8);
    p[3] = uint8_t(v);
}

inline void StoreBe64(uint8_t* p, uint64_t v) {
    for (int i = 7; i >= 0; --i) {
        p[i] = uint8_t(v & 0xFFu);
        v >>= 8;
    }
}

// ---------- SHA-256 (FIPS 180-4) ----------
struct Sha256Ctx {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t data[64];
    size_t datalen;
};

static constexpr uint32_t kSha256K[64] = {
    0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
    0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
    0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
    0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
    0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
    0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
    0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
    0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
};

void Sha256Transform(Sha256Ctx& ctx, const uint8_t block[64]) {
    uint32_t m[64];
    for (int i = 0; i < 16; ++i) {
        m[i] = LoadBe32(block + i * 4);
    }
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = Rotr32(m[i - 15], 7) ^ Rotr32(m[i - 15], 18) ^ (m[i - 15] >> 3);
        uint32_t s1 = Rotr32(m[i - 2], 17) ^ Rotr32(m[i - 2], 19) ^ (m[i - 2] >> 10);
        m[i] = m[i - 16] + s0 + m[i - 7] + s1;
    }
    uint32_t a = ctx.state[0], b = ctx.state[1], c = ctx.state[2], d = ctx.state[3];
    uint32_t e = ctx.state[4], f = ctx.state[5], g = ctx.state[6], h = ctx.state[7];
    for (int i = 0; i < 64; ++i) {
        uint32_t S1 = Rotr32(e, 6) ^ Rotr32(e, 11) ^ Rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + kSha256K[i] + m[i];
        uint32_t S0 = Rotr32(a, 2) ^ Rotr32(a, 13) ^ Rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    ctx.state[0] += a; ctx.state[1] += b; ctx.state[2] += c; ctx.state[3] += d;
    ctx.state[4] += e; ctx.state[5] += f; ctx.state[6] += g; ctx.state[7] += h;
}

void Sha256Init(Sha256Ctx& ctx) {
    ctx.datalen = 0;
    ctx.bitlen = 0;
    ctx.state[0] = 0x6a09e667u; ctx.state[1] = 0xbb67ae85u;
    ctx.state[2] = 0x3c6ef372u; ctx.state[3] = 0xa54ff53au;
    ctx.state[4] = 0x510e527fu; ctx.state[5] = 0x9b05688cu;
    ctx.state[6] = 0x1f83d9abu; ctx.state[7] = 0x5be0cd19u;
}

void Sha256Update(Sha256Ctx& ctx, const uint8_t* data, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        ctx.data[ctx.datalen++] = data[i];
        if (ctx.datalen == 64) {
            Sha256Transform(ctx, ctx.data);
            ctx.bitlen += 512;
            ctx.datalen = 0;
        }
    }
}

Digest32 Sha256Final(Sha256Ctx& ctx) {
    size_t i = ctx.datalen;
    ctx.data[i++] = 0x80;
    if (i > 56) {
        while (i < 64) ctx.data[i++] = 0;
        Sha256Transform(ctx, ctx.data);
        i = 0;
    }
    while (i < 56) ctx.data[i++] = 0;
    ctx.bitlen += uint64_t(ctx.datalen) * 8u;
    StoreBe64(ctx.data + 56, ctx.bitlen);
    Sha256Transform(ctx, ctx.data);

    Digest32 out{};
    for (int j = 0; j < 8; ++j) {
        StoreBe32(out.data() + j * 4, ctx.state[j]);
    }
    return out;
}

// ---------- AES-256 (FIPS 197) ----------
static constexpr uint8_t kSbox[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};

static constexpr uint8_t kRcon[15] = {
    0x00,0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x1b,0x36,0x6c,0xd8,0xab,0x4d
};

inline uint8_t Xtime(uint8_t x) {
    return uint8_t((x << 1) ^ ((x & 0x80u) ? 0x1bu : 0x00u));
}

struct Aes256Ctx {
    uint8_t rk[240]; // 15 round keys * 16 bytes
};

void Aes256KeyExpand(Aes256Ctx& ctx, const uint8_t key[32]) {
    std::memcpy(ctx.rk, key, 32);
    size_t generated = 32;
    size_t rcon_idx = 1;
    uint8_t temp[4];
    while (generated < 240) {
        std::memcpy(temp, ctx.rk + generated - 4, 4);
        if (generated % 32 == 0) {
            uint8_t t = temp[0];
            temp[0] = kSbox[temp[1]] ^ kRcon[rcon_idx++];
            temp[1] = kSbox[temp[2]];
            temp[2] = kSbox[temp[3]];
            temp[3] = kSbox[t];
        } else if (generated % 32 == 16) {
            temp[0] = kSbox[temp[0]];
            temp[1] = kSbox[temp[1]];
            temp[2] = kSbox[temp[2]];
            temp[3] = kSbox[temp[3]];
        }
        for (int i = 0; i < 4; ++i) {
            ctx.rk[generated] = ctx.rk[generated - 32] ^ temp[i];
            ++generated;
        }
    }
}

void Aes256EncryptBlock(const Aes256Ctx& ctx, const uint8_t in[16], uint8_t out[16]) {
    uint8_t s[16];
    for (int i = 0; i < 16; ++i) s[i] = in[i] ^ ctx.rk[i];

    for (int round = 1; round <= 14; ++round) {
        // SubBytes
        for (int i = 0; i < 16; ++i) s[i] = kSbox[s[i]];
        // ShiftRows (column-major state)
        uint8_t t;
        t = s[1]; s[1] = s[5]; s[5] = s[9]; s[9] = s[13]; s[13] = t;
        t = s[2]; s[2] = s[10]; s[10] = t;
        t = s[6]; s[6] = s[14]; s[14] = t;
        t = s[15]; s[15] = s[11]; s[11] = s[7]; s[7] = s[3]; s[3] = t;
        // MixColumns (except last round)
        if (round < 14) {
            for (int c = 0; c < 4; ++c) {
                uint8_t* col = s + c * 4;
                uint8_t a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
                uint8_t xr = a0 ^ a1 ^ a2 ^ a3;
                col[0] ^= xr ^ Xtime(a0 ^ a1);
                col[1] ^= xr ^ Xtime(a1 ^ a2);
                col[2] ^= xr ^ Xtime(a2 ^ a3);
                col[3] ^= xr ^ Xtime(a3 ^ a0);
            }
        }
        // AddRoundKey
        const uint8_t* rk = ctx.rk + round * 16;
        for (int i = 0; i < 16; ++i) s[i] ^= rk[i];
    }
    std::memcpy(out, s, 16);
}

// ---------- GHASH (GF(2^128), NIST SP 800-38D) ----------
void Gf128Mul(const uint8_t X[16], const uint8_t Y[16], uint8_t out[16]) {
    uint8_t Z[16] = {};
    uint8_t V[16];
    std::memcpy(V, Y, 16);
    for (int i = 0; i < 128; ++i) {
        if ((X[i >> 3] >> (7 - (i & 7))) & 1u) {
            for (int j = 0; j < 16; ++j) Z[j] ^= V[j];
        }
        uint8_t lsb = V[15] & 1u;
        for (int j = 15; j > 0; --j) {
            V[j] = uint8_t((V[j] >> 1) | ((V[j - 1] & 1u) << 7));
        }
        V[0] >>= 1;
        if (lsb) V[0] ^= 0xE1u;
    }
    std::memcpy(out, Z, 16);
}

void GhashUpdate(uint8_t y[16], const uint8_t h[16], const uint8_t* data, size_t len) {
    uint8_t block[16];
    size_t pos = 0;
    while (pos < len) {
        size_t chunk = (len - pos >= 16) ? 16 : (len - pos);
        std::memset(block, 0, 16);
        std::memcpy(block, data + pos, chunk);
        for (int i = 0; i < 16; ++i) y[i] ^= block[i];
        uint8_t next[16];
        Gf128Mul(y, h, next);
        std::memcpy(y, next, 16);
        pos += chunk;
    }
}

void ComputeGhash(const uint8_t h[16], const uint8_t* aad, size_t aad_len,
                  const uint8_t* ct, size_t ct_len, uint8_t out[16]) {
    std::memset(out, 0, 16);
    if (aad && aad_len > 0) GhashUpdate(out, h, aad, aad_len);
    if (ct && ct_len > 0) GhashUpdate(out, h, ct, ct_len);
    uint8_t len_block[16];
    StoreBe64(len_block, uint64_t(aad_len) * 8u);
    StoreBe64(len_block + 8, uint64_t(ct_len) * 8u);
    GhashUpdate(out, h, len_block, 16);
}

void IncCtr32(uint8_t ctr[16]) {
    uint32_t c = LoadBe32(ctr + 12) + 1u;
    StoreBe32(ctr + 12, c);
}

void Aes256Gctr(const Aes256Ctx& ctx, const uint8_t icb[16],
                const uint8_t* in, size_t len, uint8_t* out) {
    uint8_t ctr[16];
    std::memcpy(ctr, icb, 16);
    uint8_t ks[16];
    size_t pos = 0;
    while (pos < len) {
        Aes256EncryptBlock(ctx, ctr, ks);
        size_t chunk = (len - pos >= 16) ? 16 : (len - pos);
        for (size_t i = 0; i < chunk; ++i) out[pos + i] = in[pos + i] ^ ks[i];
        IncCtr32(ctr);
        pos += chunk;
    }
}

} // namespace

bool RandomBytes(uint8_t* out, size_t len) {
    if (!out || len == 0) return true;
#ifdef _WIN32
    HCRYPTPROV prov = 0;
    if (!CryptAcquireContextW(&prov, nullptr, nullptr, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT | CRYPT_SILENT)) {
        return false;
    }
    BOOL ok = CryptGenRandom(prov, static_cast<DWORD>(len), out);
    CryptReleaseContext(prov, 0);
    return ok != FALSE;
#else
    std::ifstream urandom("/dev/urandom", std::ios::binary);
    if (!urandom) return false;
    urandom.read(reinterpret_cast<char*>(out), static_cast<std::streamsize>(len));
    return urandom.good();
#endif
}

uint64_t RandomUint64() {
    uint64_t v = 0;
    RandomBytes(reinterpret_cast<uint8_t*>(&v), sizeof(v));
    if (v == 0) v = 1;
    return v;
}

std::string GenerateSecurityKey(size_t len) {
    static const char kAlphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    constexpr size_t kAlphaLen = sizeof(kAlphabet) - 1;
    std::vector<uint8_t> rnd(len);
    RandomBytes(rnd.data(), rnd.size());
    std::string out;
    out.reserve(len);
    for (size_t i = 0; i < len; ++i) {
        out.push_back(kAlphabet[rnd[i] % kAlphaLen]);
    }
    return out;
}

Digest32 Sha256(const uint8_t* data, size_t len) {
    Sha256Ctx ctx;
    Sha256Init(ctx);
    if (data && len > 0) Sha256Update(ctx, data, len);
    return Sha256Final(ctx);
}

Digest32 Sha256(const std::vector<uint8_t>& data) {
    return Sha256(data.data(), data.size());
}

Digest32 Sha256(const std::string& data) {
    return Sha256(reinterpret_cast<const uint8_t*>(data.data()), data.size());
}

Digest32 HmacSha256(const uint8_t* key, size_t key_len, const uint8_t* data, size_t data_len) {
    uint8_t kblock[64] = {};
    if (key_len > 64) {
        Digest32 hashed = Sha256(key, key_len);
        std::memcpy(kblock, hashed.data(), 32);
    } else if (key && key_len > 0) {
        std::memcpy(kblock, key, key_len);
    }

    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; ++i) {
        ipad[i] = kblock[i] ^ 0x36u;
        opad[i] = kblock[i] ^ 0x5cu;
    }

    Sha256Ctx inner;
    Sha256Init(inner);
    Sha256Update(inner, ipad, 64);
    if (data && data_len > 0) Sha256Update(inner, data, data_len);
    Digest32 ih = Sha256Final(inner);

    Sha256Ctx outer;
    Sha256Init(outer);
    Sha256Update(outer, opad, 64);
    Sha256Update(outer, ih.data(), ih.size());
    return Sha256Final(outer);
}

void Pbkdf2HmacSha256(
    const uint8_t* password, size_t password_len,
    const uint8_t* salt, size_t salt_len,
    uint32_t iterations,
    uint8_t* out, size_t out_len) {
    uint32_t block_idx = 1;
    size_t offset = 0;
    std::vector<uint8_t> salt_block(salt_len + 4);
    if (salt && salt_len > 0) std::memcpy(salt_block.data(), salt, salt_len);

    while (offset < out_len) {
        StoreBe32(salt_block.data() + salt_len, block_idx);
        Digest32 u = HmacSha256(password, password_len, salt_block.data(), salt_block.size());
        Digest32 t = u;
        for (uint32_t i = 1; i < iterations; ++i) {
            u = HmacSha256(password, password_len, u.data(), u.size());
            for (size_t j = 0; j < 32; ++j) t[j] ^= u[j];
        }
        size_t copy_len = (out_len - offset >= 32) ? 32 : (out_len - offset);
        std::memcpy(out + offset, t.data(), copy_len);
        offset += copy_len;
        ++block_idx;
    }
}

bool ConstantTimeEqual(const uint8_t* a, const uint8_t* b, size_t len) {
    uint8_t diff = 0;
    for (size_t i = 0; i < len; ++i) {
        diff |= static_cast<uint8_t>(a[i] ^ b[i]);
    }
    return diff == 0;
}

bool Aes256GcmEncrypt(
    const Key32& key,
    const Nonce12& nonce,
    const uint8_t* aad, size_t aad_len,
    const uint8_t* plaintext, size_t plaintext_len,
    uint8_t* ciphertext_out,
    Tag16& tag_out) {
    Aes256Ctx aes;
    Aes256KeyExpand(aes, key.data());

    uint8_t zero[16] = {};
    uint8_t h[16] = {};
    Aes256EncryptBlock(aes, zero, h);

    uint8_t j0[16] = {};
    std::memcpy(j0, nonce.data(), 12);
    j0[15] = 1;

    if (plaintext_len > 0) {
        uint8_t icb[16];
        std::memcpy(icb, j0, 16);
        IncCtr32(icb);
        Aes256Gctr(aes, icb, plaintext, plaintext_len, ciphertext_out);
    }

    uint8_t s[16];
    ComputeGhash(h, aad, aad_len, ciphertext_out, plaintext_len, s);

    uint8_t tag[16];
    Aes256Gctr(aes, j0, s, 16, tag);
    std::memcpy(tag_out.data(), tag, 16);
    return true;
}

bool Aes256GcmDecrypt(
    const Key32& key,
    const Nonce12& nonce,
    const uint8_t* aad, size_t aad_len,
    const uint8_t* ciphertext, size_t ciphertext_len,
    const Tag16& tag,
    uint8_t* plaintext_out) {
    Aes256Ctx aes;
    Aes256KeyExpand(aes, key.data());

    uint8_t zero[16] = {};
    uint8_t h[16] = {};
    Aes256EncryptBlock(aes, zero, h);

    uint8_t j0[16] = {};
    std::memcpy(j0, nonce.data(), 12);
    j0[15] = 1;

    uint8_t s[16];
    ComputeGhash(h, aad, aad_len, ciphertext, ciphertext_len, s);

    uint8_t expected_tag[16];
    Aes256Gctr(aes, j0, s, 16, expected_tag);
    if (!ConstantTimeEqual(expected_tag, tag.data(), 16)) {
        return false;
    }

    if (ciphertext_len > 0) {
        uint8_t icb[16];
        std::memcpy(icb, j0, 16);
        IncCtr32(icb);
        Aes256Gctr(aes, icb, ciphertext, ciphertext_len, plaintext_out);
    }
    return true;
}

Key32 DeriveMasterKey(const std::string& security_key) {
    static const char kSalt[] = "BorderlessKVM-v1-MasterKey-Salt";
    Key32 out{};
    Pbkdf2HmacSha256(
        reinterpret_cast<const uint8_t*>(security_key.data()), security_key.size(),
        reinterpret_cast<const uint8_t*>(kSalt), sizeof(kSalt) - 1,
        60000,
        out.data(), out.size());
    return out;
}

void DeriveSessionKeys(
    const Key32& master_key,
    const Nonce16& client_nonce,
    const Nonce16& server_nonce,
    Key32& out_c2s_key,
    Key32& out_s2c_key,
    std::array<uint8_t, 4>& out_c2s_nonce_prefix,
    std::array<uint8_t, 4>& out_s2c_nonce_prefix) {
    auto expand = [&](const char* label) -> Digest32 {
        std::vector<uint8_t> info;
        info.insert(info.end(), client_nonce.begin(), client_nonce.end());
        info.insert(info.end(), server_nonce.begin(), server_nonce.end());
        size_t l = std::strlen(label);
        info.insert(info.end(), label, label + l);
        return HmacSha256(master_key.data(), master_key.size(), info.data(), info.size());
    };
    out_c2s_key = expand("BKVM-C2S-KEY");
    out_s2c_key = expand("BKVM-S2C-KEY");
    Digest32 c2s_np = expand("BKVM-C2S-NONCE");
    Digest32 s2c_np = expand("BKVM-S2C-NONCE");
    std::memcpy(out_c2s_nonce_prefix.data(), c2s_np.data(), 4);
    std::memcpy(out_s2c_nonce_prefix.data(), s2c_np.data(), 4);
}

std::string HexEncode(const uint8_t* data, size_t len) {
    static const char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(len * 2);
    for (size_t i = 0; i < len; ++i) {
        out.push_back(kHex[(data[i] >> 4) & 0x0F]);
        out.push_back(kHex[data[i] & 0x0F]);
    }
    return out;
}

} // namespace crypto
} // namespace bkvm
