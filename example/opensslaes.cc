#include <array>
#include <iomanip>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <openssl/evp.h>

namespace {

using EvpCipherCtxPtr =
    std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)>;

void CheckOpenSslResult(const int result, const char* const operation) {
  if (result != 1) {
    throw std::runtime_error(operation);
  }
}

EvpCipherCtxPtr CreateCipherContext() {
  EvpCipherCtxPtr context(EVP_CIPHER_CTX_new(), &EVP_CIPHER_CTX_free);
  if (context == nullptr) {
    throw std::runtime_error("failed to create EVP cipher context");
  }
  return context;
}

std::vector<unsigned char> EncryptAes128Cbc(
    const std::vector<unsigned char>& plaintext,
    const std::array<unsigned char, 16>& key,
    const std::array<unsigned char, 16>& iv) {
  EvpCipherCtxPtr context = CreateCipherContext();

  CheckOpenSslResult(EVP_EncryptInit_ex(context.get(), EVP_aes_128_cbc(),
                                        nullptr, key.data(), iv.data()),
                     "failed to initialize AES-128-CBC encryption");

  std::vector<unsigned char> ciphertext(
      plaintext.size() + EVP_CIPHER_block_size(EVP_aes_128_cbc()));

  int written_size = 0;
  CheckOpenSslResult(EVP_EncryptUpdate(context.get(), ciphertext.data(),
                                       &written_size, plaintext.data(),
                                       static_cast<int>(plaintext.size())),
                     "failed to encrypt plaintext");

  int final_size = 0;
  CheckOpenSslResult(EVP_EncryptFinal_ex(
                         context.get(), ciphertext.data() + written_size,
                         &final_size),
                     "failed to finalize AES-128-CBC encryption");

  ciphertext.resize(static_cast<size_t>(written_size + final_size));
  return ciphertext;
}

std::vector<unsigned char> DecryptAes128Cbc(
    const std::vector<unsigned char>& ciphertext,
    const std::array<unsigned char, 16>& key,
    const std::array<unsigned char, 16>& iv) {
  EvpCipherCtxPtr context = CreateCipherContext();

  CheckOpenSslResult(EVP_DecryptInit_ex(context.get(), EVP_aes_128_cbc(),
                                        nullptr, key.data(), iv.data()),
                     "failed to initialize AES-128-CBC decryption");

  std::vector<unsigned char> plaintext(ciphertext.size());

  int written_size = 0;
  CheckOpenSslResult(EVP_DecryptUpdate(context.get(), plaintext.data(),
                                       &written_size, ciphertext.data(),
                                       static_cast<int>(ciphertext.size())),
                     "failed to decrypt ciphertext");

  int final_size = 0;
  CheckOpenSslResult(EVP_DecryptFinal_ex(
                         context.get(), plaintext.data() + written_size,
                         &final_size),
                     "failed to finalize AES-128-CBC decryption");

  plaintext.resize(static_cast<size_t>(written_size + final_size));
  return plaintext;
}

void PrintHex(const std::vector<unsigned char>& bytes) {
  for (const unsigned char byte : bytes) {
    std::cout << std::hex << std::setw(2) << std::setfill('0')
              << static_cast<unsigned int>(byte);
  }
  std::cout << std::dec << '\n';
}

}  // namespace

int main() {
  try {
    const std::string_view plaintext = "Hello,AES!";
    const std::array<unsigned char, 16> key = {'t', 'h', 'i', 's', 'i', 's',
                                               'k', 'e', 'y', '1', '2', '3',
                                               '4', '5', '6'};
    const std::array<unsigned char, 16> iv = {0, 0, 0, 0, 0, 0, 0, 0,
                                              0, 0, 0, 0, 0, 0, 0, 0};
    const std::vector<unsigned char> plaintext_bytes(plaintext.begin(),
                                                     plaintext.end());

    const std::vector<unsigned char> ciphertext =
        EncryptAes128Cbc(plaintext_bytes, key, iv);
    const std::vector<unsigned char> decrypted_bytes =
        DecryptAes128Cbc(ciphertext, key, iv);
    const std::string decrypted_text(decrypted_bytes.begin(),
                                     decrypted_bytes.end());

    std::cout << "Ciphertext: ";
    PrintHex(ciphertext);
    std::cout << "Decrypted text: " << decrypted_text << '\n';
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
