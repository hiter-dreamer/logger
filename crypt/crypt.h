#pragma once

#include <cstddef>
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
  virtual std::string Decrypt(const void* data, size_t size) = 0;
};
} // namespace crypt

} // namespace logger
