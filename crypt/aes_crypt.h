#pragma once

#include "crypt/crypt.h"

#include "cryptopp/aes.h"
#include "cryptopp/gcm.h"
#include "cryptopp/osrng.h"

namespace logger {
namespace crypt {
class AESCrypt final : public Crypt {
 public:
  AESCrypt(std::string binary_key);
  ~AESCrypt() = default;

  static std::string GenerateKeyBinary();

  void Encrypt(const void* input, size_t input_size,
               std::string& output) override;

  void EncryptAppend(const void* input, size_t input_size,
                     std::string* output) override;

  std::string Decrypt(const void* data, size_t size) override;

 private:
  std::string key_;
  CryptoPP::AutoSeededRandomPool random_pool_;
  CryptoPP::GCM<CryptoPP::AES>::Encryption encryption_;
  CryptoPP::GCM<CryptoPP::AES>::Decryption decryption_;
};

} // namespace crypt

} // namespace logger
