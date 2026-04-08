#pragma once

#include <cstddef>
#include <stdexcept>
#include <string>

namespace logger {
namespace crypt {

struct ECDHKeyPair {
  std::string private_key;
  std::string public_key;
};

ECDHKeyPair GenECDHKey();

std::string GenECDHSharedSecret(const std::string& client_pri,
                                const std::string& server_pub);
std::string BinaryKeyToHex(const std::string& binary_key);

std::string HexKeyToBinary(const std::string& hex_key);

std::string BinaryToBase64(const std::string& binary_data);

std::string Base64ToBinary(const std::string& base64_data);

class Crypt {
 public:
  virtual ~Crypt() = default;

  virtual void Encrypt(const void* input, size_t input_size,
                       std::string& output) = 0;

  virtual void EncryptAppend(const void* input, size_t input_size,
                             std::string* output) {
    if (output == nullptr) {
      throw std::invalid_argument("Crypt::EncryptAppend output is null");
    }
    std::string encrypted_output;
    Encrypt(input, input_size, encrypted_output);
    output->append(encrypted_output.data(), encrypted_output.size());
  }

  virtual std::string Decrypt(const void* data, size_t size) = 0;
};
} // namespace crypt

} // namespace logger
