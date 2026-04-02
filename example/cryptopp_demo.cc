#include "crypt/crypt.h"

#include <exception>
#include <iostream>
#include <string>

int main() {
  try {
    const logger::crypt::ECDHKeyPair client_key = logger::crypt::GenECDHKey();
    const logger::crypt::ECDHKeyPair server_key = logger::crypt::GenECDHKey();

    const std::string client_secret = logger::crypt::GenECDHSharedSecret(
        client_key.private_key, server_key.public_key);
    const std::string server_secret = logger::crypt::GenECDHSharedSecret(
        server_key.private_key, client_key.public_key);

    std::cout << "client public key hex="
              << logger::crypt::BinaryKeyToHex(client_key.public_key) << '\n';
    std::cout << "server public key hex="
              << logger::crypt::BinaryKeyToHex(server_key.public_key) << '\n';
    std::cout << "shared secret hex="
              << logger::crypt::BinaryKeyToHex(client_secret) << '\n';
    std::cout << "round trip ok=" << std::boolalpha
              << (client_secret == server_secret) << '\n';
    return client_secret == server_secret ? 0 : 1;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
