#include "crypt/aes_crypt.h"
#include "crypt/crypt.h"

#include <exception>
#include <iostream>
#include <string>

#include "cryptopp/filters.h"
#include "cryptopp/sha.h"

namespace {

constexpr size_t kGcmNonceSize = 12;
constexpr size_t kGcmTagSize = 16;
constexpr size_t kAes128KeySize = 16;

void PrintField(const char* const name, const std::string& value) {
  std::cout << name << ": " << value << '\n';
}

std::string DeriveAesKeyBinaryFromSharedSecret(
    const std::string& shared_secret_binary) {
  std::string digest;
  // SHA256 先把 ECDH 共享密钥压缩成稳定摘要，再截取前16字节做 AES-128 key。
  CryptoPP::SHA256 hash;
  CryptoPP::StringSource(
      shared_secret_binary, true,
      new CryptoPP::HashFilter(hash, new CryptoPP::StringSink(digest)));
  return digest.substr(0, kAes128KeySize);
}

}  // namespace

int main() {
  try {
    // 模拟一条待加密传输的日志原文。
    const std::string plaintext =
        "[2026-04-03 21:30:15] [I] [order_service.cc:128] [1024:7] "
        "create order success, order_id=202604030001";

    // 发送方和接收方各自生成一套 ECDH 密钥对，后续只交换公钥。
    const logger::crypt::ECDHKeyPair sender_key_pair =
        logger::crypt::GenECDHKey();
    const logger::crypt::ECDHKeyPair receiver_key_pair =
        logger::crypt::GenECDHKey();

    // 双方使用“自己的私钥 + 对方的公钥”推导出相同共享密钥。
    const std::string sender_shared_secret = logger::crypt::GenECDHSharedSecret(
        sender_key_pair.private_key, receiver_key_pair.public_key);
    const std::string receiver_shared_secret =
        logger::crypt::GenECDHSharedSecret(receiver_key_pair.private_key,
                                           sender_key_pair.public_key);

    // 再从共享密钥派生出同一把 AES-128 key，供后续对称加解密使用。
    const std::string sender_aes_key_binary =
        DeriveAesKeyBinaryFromSharedSecret(sender_shared_secret);
    const std::string receiver_aes_key_binary =
        DeriveAesKeyBinaryFromSharedSecret(receiver_shared_secret);

    logger::crypt::AESCrypt sender_crypt(sender_aes_key_binary);
    logger::crypt::AESCrypt receiver_crypt(receiver_aes_key_binary);

    // 发送方只需要明文和 key，即可得到可传输的 payload_base64。
    std::string payload_base64;
    sender_crypt.Encrypt(plaintext.data(), plaintext.size(), payload_base64);

    // 这里额外拆出 nonce/ciphertext/tag，只是为了演示 GCM 载荷结构。
    const std::string binary_payload =
        logger::crypt::Base64ToBinary(payload_base64);
    const std::string nonce = binary_payload.substr(0, kGcmNonceSize);
    const std::string ciphertext = binary_payload.substr(
        kGcmNonceSize, binary_payload.size() - kGcmNonceSize - kGcmTagSize);
    const std::string tag =
        binary_payload.substr(binary_payload.size() - kGcmTagSize);

    // 接收方拿到 payload_base64 后，用同一把 key 解密并校验 tag。
    const std::string decrypted_text =
        receiver_crypt.Decrypt(payload_base64.data(), payload_base64.size());

    PrintField("plaintext", plaintext);
    PrintField("sender_public_key_hex",
               logger::crypt::BinaryKeyToHex(sender_key_pair.public_key));
    PrintField("receiver_public_key_hex",
               logger::crypt::BinaryKeyToHex(receiver_key_pair.public_key));
    PrintField("sender_shared_secret_hex",
               logger::crypt::BinaryKeyToHex(sender_shared_secret));
    PrintField("receiver_shared_secret_hex",
               logger::crypt::BinaryKeyToHex(receiver_shared_secret));
    PrintField("sender_aes_key_hex",
               logger::crypt::BinaryKeyToHex(sender_aes_key_binary));
    PrintField("receiver_aes_key_hex",
               logger::crypt::BinaryKeyToHex(receiver_aes_key_binary));
    PrintField("payload_base64", payload_base64);
    PrintField("payload_hex_for_debug",
               logger::crypt::BinaryKeyToHex(binary_payload));
    PrintField("nonce_hex_for_debug", logger::crypt::BinaryKeyToHex(nonce));
    PrintField("ciphertext_hex_for_debug",
               logger::crypt::BinaryKeyToHex(ciphertext));
    PrintField("tag_hex_for_debug", logger::crypt::BinaryKeyToHex(tag));
    PrintField("decrypted_text", decrypted_text);
    PrintField("shared_secret_match",
               sender_shared_secret == receiver_shared_secret ? "true"
                                                              : "false");
    PrintField("aes_key_match",
               sender_aes_key_binary == receiver_aes_key_binary ? "true"
                                                                 : "false");
    PrintField("round_trip_ok", decrypted_text == plaintext ? "true" : "false");
    return decrypted_text == plaintext ? 0 : 1;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
