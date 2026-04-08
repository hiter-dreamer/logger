#include "crypt/aes_crypt.h"

#include <stdexcept>

#include "cryptopp/cryptlib.h"
#include "cryptopp/filters.h"

namespace logger {
namespace crypt {

namespace {

constexpr size_t kGcmNonceSize = 12;
constexpr size_t kGcmTagSize = 16;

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

std::string GenerateRandomBytes(CryptoPP::AutoSeededRandomPool* random_pool,
                                const size_t size) {
  if (random_pool == nullptr) {
    throw std::invalid_argument("GenerateRandomBytes random_pool is null");
  }
  std::string bytes(size, '\0');
  // GenerateBlock 生成指定长度的安全随机字节。
  random_pool->GenerateBlock(reinterpret_cast<CryptoPP::byte*>(bytes.data()),
                             bytes.size());
  return bytes;
}

void EncryptWithNonceAppend(const void* const input, const size_t input_size,
                            std::string* output,
                            CryptoPP::GCM<CryptoPP::AES>::Encryption* encryption) {
  if (output == nullptr) {
    throw std::invalid_argument("EncryptWithNonceAppend output is null");
  }
  if (encryption == nullptr) {
    throw std::invalid_argument("EncryptWithNonce encryption is null");
  }
  // AuthenticatedEncryptionFilter 会同时输出密文和认证 tag。
  CryptoPP::AuthenticatedEncryptionFilter encryptor(
      *encryption, new CryptoPP::StringSink(*output), false, kGcmTagSize);
  encryptor.Put(reinterpret_cast<const CryptoPP::byte*>(input), input_size);
  encryptor.MessageEnd();
}

std::string DecryptWithNonce(const void* const data, const size_t size,
                             CryptoPP::GCM<CryptoPP::AES>::Decryption* decryption) {
  if (decryption == nullptr) {
    throw std::invalid_argument("DecryptWithNonce decryption is null");
  }
  std::string plaintext;
  // AuthenticatedDecryptionFilter 会在解密时校验 tag，不通过则抛异常。
  CryptoPP::AuthenticatedDecryptionFilter decryptor(
      *decryption, new CryptoPP::StringSink(plaintext),
      CryptoPP::AuthenticatedDecryptionFilter::THROW_EXCEPTION, kGcmTagSize);
  decryptor.Put(reinterpret_cast<const CryptoPP::byte*>(data), size);
  decryptor.MessageEnd();
  return plaintext;
}

} // namespace

AESCrypt::AESCrypt(std::string binary_key) : key_(std::move(binary_key)) {
  ValidateAesKeySize(key_);
}

void AESCrypt::Encrypt(const void* input, const size_t input_size,
                       std::string& output) {
  output.clear();
  EncryptAppend(input, input_size, &output);
}

void AESCrypt::EncryptAppend(const void* input, const size_t input_size,
                             std::string* output) {
  if (output == nullptr) {
    throw std::invalid_argument("AESCrypt::EncryptAppend output is null");
  }
  const std::string binary_nonce =
      GenerateRandomBytes(&random_pool_, kGcmNonceSize);
  // SetKeyWithIV 设置密钥和 nonce，GCM 要求同一密钥下 nonce 不能重复。
  encryption_.SetKeyWithIV(
      reinterpret_cast<const CryptoPP::byte*>(key_.data()), key_.size(),
      reinterpret_cast<const CryptoPP::byte*>(binary_nonce.data()),
      binary_nonce.size());
  output->reserve(output->size() + binary_nonce.size() + input_size +
                  kGcmTagSize);
  output->append(binary_nonce.data(), binary_nonce.size());
  EncryptWithNonceAppend(input, input_size, output, &encryption_);
}

std::string AESCrypt::Decrypt(const void* data, const size_t size) {
  const std::string binary_payload(reinterpret_cast<const char*>(data), size);
  // GCM 载荷格式是 nonce || ciphertext || tag，最短也要容纳 nonce 和 tag。
  if (binary_payload.size() < kGcmNonceSize + kGcmTagSize) {
    throw std::invalid_argument(
        "cipher payload is shorter than GCM nonce and tag size");
  }
  const std::string binary_nonce = binary_payload.substr(0, kGcmNonceSize);
  const std::string binary_ciphertext = binary_payload.substr(kGcmNonceSize);
  // SetKeyWithIV 设置密钥和 nonce，后续会据此验证 tag。
  decryption_.SetKeyWithIV(
      reinterpret_cast<const CryptoPP::byte*>(key_.data()), key_.size(),
      reinterpret_cast<const CryptoPP::byte*>(binary_nonce.data()),
      binary_nonce.size());
  return DecryptWithNonce(binary_ciphertext.data(), binary_ciphertext.size(),
                          &decryption_);
}

std::string AESCrypt::GenerateKeyBinary() {
  CryptoPP::AutoSeededRandomPool random_pool;
  const std::string binary_key =
      GenerateRandomBytes(&random_pool, CryptoPP::AES::DEFAULT_KEYLENGTH);
  return binary_key;
}

} // namespace crypt
} // namespace logger
