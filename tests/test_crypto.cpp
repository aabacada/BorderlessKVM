#include "core/crypto.h"
#include "test_harness.h"

#include <cstring>
#include <string>
#include <vector>

using namespace bkvm::crypto;

static std::vector<uint8_t> FromHex(const char* hex) {
    std::vector<uint8_t> out;
    size_t n = std::strlen(hex);
    for (size_t i = 0; i + 1 < n; i += 2) {
        auto val = [](char c) -> uint8_t {
            if (c >= '0' && c <= '9') return uint8_t(c - '0');
            if (c >= 'a' && c <= 'f') return uint8_t(c - 'a' + 10);
            if (c >= 'A' && c <= 'F') return uint8_t(c - 'A' + 10);
            return 0;
        };
        out.push_back(uint8_t((val(hex[i]) << 4) | val(hex[i + 1])));
    }
    return out;
}

bool TestCrypto() {
    // 1. SHA-256("abc")
    Digest32 h = Sha256("abc");
    CHECK_EQ(HexEncode(h.data(), h.size()),
             "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

    // 2. HMAC-SHA256 RFC 4231 Test Case 2 (key = "Jefe", data = "what do ya want for nothing?")
    const char* hmac_key = "Jefe";
    const char* hmac_data = "what do ya want for nothing?";
    Digest32 mac = HmacSha256(
        reinterpret_cast<const uint8_t*>(hmac_key), std::strlen(hmac_key),
        reinterpret_cast<const uint8_t*>(hmac_data), std::strlen(hmac_data));
    CHECK_EQ(HexEncode(mac.data(), mac.size()),
             "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");

    // 3. PBKDF2-HMAC-SHA256 ("password", "salt", c=2, dkLen=32)
    uint8_t dk[32] = {};
    Pbkdf2HmacSha256(
        reinterpret_cast<const uint8_t*>("password"), 8,
        reinterpret_cast<const uint8_t*>("salt"), 4,
        2, dk, 32);
    CHECK_EQ(HexEncode(dk, 32),
             "ae4d0c95af6b46d32d0adff928f06dd02a303f8ef3c251dfd6e2d85a95474c43");

    // 4. NIST SP 800-38D / GCM Test Case 16 (AES-256-GCM, 96-bit IV, 128-bit tag, AAD)
    auto k_vec = FromHex("feffe9928665731c6d6a8f9467308308feffe9928665731c6d6a8f9467308308");
    auto iv_vec = FromHex("cafebabefacedbaddecaf888");
    auto pt_vec = FromHex(
        "d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a72"
        "1c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b39");
    auto aad_vec = FromHex("feedfacedeadbeeffeedfacedeadbeefabaddad2");
    const char* exp_ct =
        "522dc1f099567d07f47f37a32a84427d643a8cdcbfe5c0c97598a2bd2555d1aa"
        "8cb08e48590dbb3da7b08b1056828838c5f61e6393ba7a0abcc9f662";
    const char* exp_tag = "76fc6ece0f4e1768cddf8853bb2d551b";

    Key32 key{};
    Nonce12 nonce{};
    std::memcpy(key.data(), k_vec.data(), 32);
    std::memcpy(nonce.data(), iv_vec.data(), 12);

    std::vector<uint8_t> ct(pt_vec.size());
    Tag16 tag{};
    CHECK(Aes256GcmEncrypt(key, nonce, aad_vec.data(), aad_vec.size(),
                           pt_vec.data(), pt_vec.size(), ct.data(), tag));
    CHECK_EQ(HexEncode(ct.data(), ct.size()), exp_ct);
    CHECK_EQ(HexEncode(tag.data(), tag.size()), exp_tag);

    std::vector<uint8_t> dec(ct.size());
    CHECK(Aes256GcmDecrypt(key, nonce, aad_vec.data(), aad_vec.size(),
                           ct.data(), ct.size(), tag, dec.data()));
    CHECK(dec == pt_vec);

    // 5. Tamper rejection (ciphertext, AAD, tag)
    ct[0] ^= 0x01;
    CHECK(!Aes256GcmDecrypt(key, nonce, aad_vec.data(), aad_vec.size(),
                            ct.data(), ct.size(), tag, dec.data()));
    ct[0] ^= 0x01;

    tag[15] ^= 0x80;
    CHECK(!Aes256GcmDecrypt(key, nonce, aad_vec.data(), aad_vec.size(),
                            ct.data(), ct.size(), tag, dec.data()));
    tag[15] ^= 0x80;

    aad_vec[0] ^= 0x01;
    CHECK(!Aes256GcmDecrypt(key, nonce, aad_vec.data(), aad_vec.size(),
                            ct.data(), ct.size(), tag, dec.data()));

    // 6. Security key generator
    std::string sk = GenerateSecurityKey(16);
    CHECK_EQ(sk.size(), 16u);
    CHECK(sk != GenerateSecurityKey(16));

    return true;
}
