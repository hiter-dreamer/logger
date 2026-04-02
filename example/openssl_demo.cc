#include <array>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <openssl/param_build.h>

namespace {

using EvpPkeyPtr = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
using EvpPkeyCtxPtr = std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)>;

void CheckOpenSslResult(const int result, const char* const operation) {
  if (result <= 0) {
    throw std::runtime_error(operation);
  }
}

EvpPkeyPtr GenerateEcKeyPair() {
  // EVP_PKEY_CTX_new_from_name 按算法名称创建上下文，这里选择 EC。
  EvpPkeyCtxPtr param_ctx(EVP_PKEY_CTX_new_from_name(nullptr, "EC", nullptr),
                          &EVP_PKEY_CTX_free);
  if (param_ctx == nullptr) {
    throw std::runtime_error("failed to create EC parameter context");
  }

  // paramgen_init 初始化参数生成流程。
  CheckOpenSslResult(EVP_PKEY_paramgen_init(param_ctx.get()),
                     "failed to initialize EC parameter generation");
  // set_group_name 指定椭圆曲线名称，这里使用 prime256v1。
  CheckOpenSslResult(
      EVP_PKEY_CTX_set_group_name(param_ctx.get(), "prime256v1"),
      "failed to set EC group name");

  EVP_PKEY* params_raw = nullptr;
  // paramgen 生成一份 EC 参数对象，后续据此生成密钥对。
  CheckOpenSslResult(EVP_PKEY_paramgen(param_ctx.get(), &params_raw),
                     "failed to generate EC parameters");
  EvpPkeyPtr params(params_raw, &EVP_PKEY_free);

  // 基于曲线参数创建密钥生成上下文。
  EvpPkeyCtxPtr key_ctx(EVP_PKEY_CTX_new(params.get(), nullptr), &EVP_PKEY_CTX_free);
  if (key_ctx == nullptr) {
    throw std::runtime_error("failed to create EC key generation context");
  }

  // keygen_init 初始化密钥对生成流程。
  CheckOpenSslResult(EVP_PKEY_keygen_init(key_ctx.get()),
                     "failed to initialize EC key generation");

  EVP_PKEY* key_raw = nullptr;
  // keygen 真正生成公私钥对，结果统一用 EVP_PKEY 表示。
  CheckOpenSslResult(EVP_PKEY_keygen(key_ctx.get(), &key_raw),
                     "failed to generate EC key pair");
  return EvpPkeyPtr(key_raw, &EVP_PKEY_free);
}

std::vector<unsigned char> DeriveSharedSecret(EVP_PKEY* const private_key,
                                              EVP_PKEY* const peer_key) {
  // derive 上下文持有本端私钥，用于执行 ECDH 共享密钥推导。
  EvpPkeyCtxPtr derive_ctx(EVP_PKEY_CTX_new(private_key, nullptr), &EVP_PKEY_CTX_free);
  if (derive_ctx == nullptr) {
    throw std::runtime_error("failed to create ECDH derive context");
  }

  // derive_init 初始化共享密钥推导流程。
  CheckOpenSslResult(EVP_PKEY_derive_init(derive_ctx.get()),
                     "failed to initialize ECDH derive");
  // set_peer 设置对端公钥，ECDH 会用本端私钥和它一起推导共享密钥。
  CheckOpenSslResult(EVP_PKEY_derive_set_peer(derive_ctx.get(), peer_key),
                     "failed to set ECDH peer key");

  size_t secret_len = 0;
  // 第一次 derive 只查询输出长度，不写入实际数据。
  CheckOpenSslResult(EVP_PKEY_derive(derive_ctx.get(), nullptr, &secret_len),
                     "failed to query shared secret size");

  std::vector<unsigned char> secret(secret_len);
  // 第二次 derive 按查询到的长度写入真正的共享密钥。
  CheckOpenSslResult(
      EVP_PKEY_derive(derive_ctx.get(), secret.data(), &secret_len),
      "failed to derive shared secret");
  secret.resize(secret_len);
  return secret;
}

}  // namespace

int main() {
  try {
    const EvpPkeyPtr alice_key = GenerateEcKeyPair();
    const EvpPkeyPtr bob_key = GenerateEcKeyPair();

    const std::vector<unsigned char> alice_secret =
        DeriveSharedSecret(alice_key.get(), bob_key.get());
    const std::vector<unsigned char> bob_secret =
        DeriveSharedSecret(bob_key.get(), alice_key.get());

    if (alice_secret == bob_secret) {
      std::cout << "Shared secret computed successfully!\n";
      return 0;
    }

    std::cout << "Shared secret computation failed!\n";
    return 1;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
