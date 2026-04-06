#include "crypt/aes_crypt.h"

#include <stdexcept>
#include <utility>

#include "cryptopp/aes.h"
#include "cryptopp/cryptlib.h"
#include "cryptopp/filters.h"
#include "cryptopp/gcm.h"
#include "cryptopp/osrng.h"

namespace logger {
namespace crypt {

namespace {

constexpr size_t kGcmNonceSize = 12;
constexpr size_t kGcmTagSize = 16;

void ValidateKeySize(const std::string& key, const size_t expected_size,
                     const char* const key_name) {
  if (key.size() != expected_size) {
    throw std::invalid_argument(
        std::string("invalid ") + key_name +
        " size, expected=" + std::to_string(expected_size) +
        ", actual=" + std::to_string(key.size()));
  }
}

void ValidateAesKeySize(const std::string& key) {
  const size_t min_size = CryptoPP::AES::MIN_KEYLENGTH;
  const size_t max_size = CryptoPP::AES::MAX_KEYLENGTH;
  const size_t multiple = CryptoPP::AES::KEYLENGTH_MULTIPLE;
  if (key.size() >= min_size && key.size() <= max_size &&
      (key.size() - min_size) % multiple == 0) {
    return;
  }

  throw std::invalid_argument("invalid AES key size, expected one of 16/24/32, actual=" +
                              std::to_string(key.size()));
}

std::string GenerateRandomBytes(const size_t size) {
  CryptoPP::AutoSeededRandomPool random_pool;
  std::string bytes(size, '\0');
  // GenerateBlock 生成指定长度的安全随机字节。
  random_pool.GenerateBlock(reinterpret_cast<CryptoPP::byte*>(bytes.data()),
                            bytes.size());
  return bytes;
}

std::string EncryptWithNonce(const void* const input, const size_t input_size,
                             const std::string& binary_key,
                             const std::string& binary_nonce) {
  std::string ciphertext;
  // GCM<AES>::Encryption 负责组合 AES-GCM 加密与认证流程。
  CryptoPP::GCM<CryptoPP::AES>::Encryption encryption;
  // SetKeyWithIV 设置密钥和 nonce，GCM 要求同一密钥下 nonce 不能重复。
  encryption.SetKeyWithIV(
      reinterpret_cast<const CryptoPP::byte*>(binary_key.data()),
      binary_key.size(),
      reinterpret_cast<const CryptoPP::byte*>(binary_nonce.data()),
      binary_nonce.size());
  // AuthenticatedEncryptionFilter 会同时输出密文和认证 tag。
  CryptoPP::AuthenticatedEncryptionFilter encryptor(
      encryption, new CryptoPP::StringSink(ciphertext), false, kGcmTagSize);
  encryptor.Put(reinterpret_cast<const CryptoPP::byte*>(input), input_size);
  encryptor.MessageEnd();
  return ciphertext;
}

std::string DecryptWithNonce(const void* const data, const size_t size,
                             const std::string& binary_key,
                             const std::string& binary_nonce) {
  std::string plaintext;
  // GCM<AES>::Decryption 负责 AES-GCM 解密与 tag 校验。
  CryptoPP::GCM<CryptoPP::AES>::Decryption decryption;
  // SetKeyWithIV 设置密钥和 nonce，后续会据此验证 tag。
  decryption.SetKeyWithIV(
      reinterpret_cast<const CryptoPP::byte*>(binary_key.data()),
      binary_key.size(),
      reinterpret_cast<const CryptoPP::byte*>(binary_nonce.data()),
      binary_nonce.size());
  // AuthenticatedDecryptionFilter 会在解密时校验 tag，不通过则抛异常。
  CryptoPP::AuthenticatedDecryptionFilter decryptor(
      decryption, new CryptoPP::StringSink(plaintext),
      CryptoPP::AuthenticatedDecryptionFilter::THROW_EXCEPTION, kGcmTagSize);
  decryptor.Put(reinterpret_cast<const CryptoPP::byte*>(data), size);
  decryptor.MessageEnd();
  return plaintext;
}

std::pair<std::string, std::string>
SplitNonceAndCiphertext(const std::string& binary_payload) {
  // GCM 载荷格式是 nonce || ciphertext || tag，最短也要容纳 nonce 和 tag。
  if (binary_payload.size() < kGcmNonceSize + kGcmTagSize) {
    throw std::invalid_argument(
        "cipher payload is shorter than GCM nonce and tag size");
  }
  // first  = nonce   second = ciphertext || tag
  return std::make_pair(binary_payload.substr(0, kGcmNonceSize),
                        binary_payload.substr(kGcmNonceSize));
}

} // namespace

AESCrypt::AESCrypt(std::string binary_key) : key_(std::move(binary_key)) {
  ValidateAesKeySize(key_);
}

void AESCrypt::Encrypt(const void* input, const size_t input_size,
                       std::string& output) {
  const std::string binary_nonce = GenerateRandomBytes(kGcmNonceSize);
  const std::string binary_ciphertext =
      EncryptWithNonce(input, input_size, key_, binary_nonce);
  const std::string binary_payload = binary_nonce + binary_ciphertext;
  output = BinaryToBase64(binary_payload);
}

std::string AESCrypt::Decrypt(const void* data, const size_t size) {
  const std::string base64_payload(reinterpret_cast<const char*>(data), size);
  const std::string binary_payload = Base64ToBinary(base64_payload);
  const std::pair<std::string, std::string> nonce_and_ciphertext =
      SplitNonceAndCiphertext(binary_payload);
  return DecryptWithNonce(nonce_and_ciphertext.second.data(),
                          nonce_and_ciphertext.second.size(), key_,
                          nonce_and_ciphertext.first);
}

std::string AESCrypt::GenerateKeyBinary() {
  const std::string binary_key =
      GenerateRandomBytes(CryptoPP::AES::DEFAULT_KEYLENGTH);
  return binary_key;
}

} // namespace crypt
} // namespace logger
