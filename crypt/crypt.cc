#include "crypt/crypt.h"

#include <stdexcept>

#include "cryptopp/base64.h"
#include "cryptopp/cryptlib.h"
#include "cryptopp/eccrypto.h"
#include "cryptopp/filters.h"
#include "cryptopp/hex.h"
#include "cryptopp/oids.h"
#include "cryptopp/osrng.h"

namespace logger {
namespace crypt {

namespace {

CryptoPP::SecByteBlock ToSecByteBlock(const std::string& input) {
  // 将 string 里的原始字节包装成 Crypto++ 可直接使用的缓冲区。
  return CryptoPP::SecByteBlock(
      reinterpret_cast<const CryptoPP::byte*>(input.data()), input.size());
}

void ValidateKeySize(const std::string& key, const size_t expected_size,
                     const char* const key_name) {
  if (key.size() != expected_size) {
    throw std::invalid_argument(std::string("invalid ") + key_name +
                                " size, expected=" +
                                std::to_string(expected_size) + ", actual=" +
                                std::to_string(key.size()));
  }
}

}  // namespace

std::string BinaryKeyToHex(const std::string& binary_key) {
  std::string hex_key;
  // HexEncoder 负责把二进制字节流编码成十六进制文本。
  CryptoPP::HexEncoder encoder;
  encoder.Attach(new CryptoPP::StringSink(hex_key));
  encoder.Put(reinterpret_cast<const CryptoPP::byte*>(binary_key.data()),
              binary_key.size());
  // MessageEnd 通知过滤器输入结束并刷新剩余输出。
  encoder.MessageEnd();
  return hex_key;
}

std::string HexKeyToBinary(const std::string& hex_key) {
  std::string binary_key;
  // HexDecoder 负责把十六进制文本还原成原始二进制。
  CryptoPP::HexDecoder decoder;
  decoder.Attach(new CryptoPP::StringSink(binary_key));
  decoder.Put(reinterpret_cast<const CryptoPP::byte*>(hex_key.data()),
              hex_key.size());
  // MessageEnd 通知过滤器输入结束并刷新剩余输出。
  decoder.MessageEnd();
  return binary_key;
}

std::string BinaryToBase64(const std::string& binary_data) {
  std::string base64_data;
  // Base64Encoder 负责把二进制字节流编码成 Base64 文本。
  CryptoPP::Base64Encoder encoder(nullptr, false);
  encoder.Attach(new CryptoPP::StringSink(base64_data));
  encoder.Put(reinterpret_cast<const CryptoPP::byte*>(binary_data.data()),
              binary_data.size());
  // MessageEnd 通知过滤器输入结束并刷新剩余输出。
  encoder.MessageEnd();
  return base64_data;
}

std::string Base64ToBinary(const std::string& base64_data) {
  std::string binary_data;
  // Base64Decoder 负责把 Base64 文本还原成原始二进制。
  CryptoPP::Base64Decoder decoder;
  decoder.Attach(new CryptoPP::StringSink(binary_data));
  decoder.Put(reinterpret_cast<const CryptoPP::byte*>(base64_data.data()),
              base64_data.size());
  // MessageEnd 通知过滤器输入结束并刷新剩余输出。
  decoder.MessageEnd();
  return binary_data;
}

ECDHKeyPair GenECDHKey() {
  // AutoSeededRandomPool 提供生成私钥所需的安全随机数。
  CryptoPP::AutoSeededRandomPool rnd;
  // Domain 描述 ECDH 算法及所选曲线参数，这里固定为 secp256r1。
  CryptoPP::ECDH<CryptoPP::ECP>::Domain dh(CryptoPP::ASN1::secp256r1());
  // SecByteBlock 是 Crypto++ 常用的字节缓冲区类型。
  CryptoPP::SecByteBlock pri(dh.PrivateKeyLength());
  CryptoPP::SecByteBlock pub(dh.PublicKeyLength());
  // GenerateKeyPair 根据曲线参数生成一对私钥和公钥。
  dh.GenerateKeyPair(rnd, pri, pub);
  return ECDHKeyPair{
      std::string(reinterpret_cast<const char*>(pri.data()), pri.size()),
      std::string(reinterpret_cast<const char*>(pub.data()), pub.size())};
}

std::string GenECDHSharedSecret(const std::string& client_pri,
                                const std::string& server_pub) {
  // 双方必须基于相同曲线参数协商共享密钥。
  CryptoPP::ECDH<CryptoPP::ECP>::Domain dh(CryptoPP::ASN1::secp256r1());
  ValidateKeySize(client_pri, dh.PrivateKeyLength(), "client private key");
  ValidateKeySize(server_pub, dh.PublicKeyLength(), "server public key");

  CryptoPP::SecByteBlock shared(dh.AgreedValueLength());
  CryptoPP::SecByteBlock pub = ToSecByteBlock(server_pub);
  CryptoPP::SecByteBlock priv = ToSecByteBlock(client_pri);
  // Agree 使用本端私钥和对端公钥推导共享密钥。
  if (!dh.Agree(shared, priv, pub)) {
    throw std::runtime_error("failed to derive shared secret");
  }
  return std::string(reinterpret_cast<const char*>(shared.data()),
                     shared.size());
}

}  // namespace crypt

}  // namespace logger
