#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace bkvm {
namespace crypto {

using Digest32 = std::array<uint8_t, 32>;
using Key32 = std::array<uint8_t, 32>;
using Nonce12 = std::array<uint8_t, 12>;
using Nonce16 = std::array<uint8_t, 16>;
using Tag16 = std::array<uint8_t, 16>;

bool RandomBytes(uint8_t* out, size_t len);
uint64_t RandomUint64();
std::string GenerateSecurityKey(size_t len = 16);

Digest32 Sha256(const uint8_t* data, size_t len);
Digest32 Sha256(const std::vector<uint8_t>& data);
Digest32 Sha256(const std::string& data);

Digest32 HmacSha256(const uint8_t* key, size_t key_len, const uint8_t* data, size_t data_len);

void Pbkdf2HmacSha256(
    const uint8_t* password, size_t password_len,
    const uint8_t* salt, size_t salt_len,
    uint32_t iterations,
    uint8_t* out, size_t out_len);

bool ConstantTimeEqual(const uint8_t* a, const uint8_t* b, size_t len);

// AES-256-GCM (NIST SP 800-38D)
bool Aes256GcmEncrypt(
    const Key32& key,
    const Nonce12& nonce,
    const uint8_t* aad, size_t aad_len,
    const uint8_t* plaintext, size_t plaintext_len,
    uint8_t* ciphertext_out,
    Tag16& tag_out);

bool Aes256GcmDecrypt(
    const Key32& key,
    const Nonce12& nonce,
    const uint8_t* aad, size_t aad_len,
    const uint8_t* ciphertext, size_t ciphertext_len,
    const Tag16& tag,
    uint8_t* plaintext_out);

// Key derivation helpers for BorderlessKVM
Key32 DeriveMasterKey(const std::string& security_key);
void DeriveSessionKeys(
    const Key32& master_key,
    const Nonce16& client_nonce,
    const Nonce16& server_nonce,
    Key32& out_c2s_key,
    Key32& out_s2c_key,
    std::array<uint8_t, 4>& out_c2s_nonce_prefix,
    std::array<uint8_t, 4>& out_s2c_nonce_prefix);

std::string HexEncode(const uint8_t* data, size_t len);

} // namespace crypto
} // namespace bkvm
