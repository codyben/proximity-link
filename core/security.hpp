#pragma once
#include "protocol.hpp"
#include <memory>
#include <openssl/evp.h>
#include <openssl/ssl.h>

namespace pl {
void random_bytes(std::span<std::uint8_t>);
Fingerprint sha256(View);
constexpr std::size_t signing_key_size = 1952, signature_size = 3309;
using SigningKey = std::array<std::uint8_t,signing_key_size>;
using Key = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
Fingerprint identity_fingerprint(View);
class Identity {
    Key signing_{nullptr,EVP_PKEY_free};
    std::unique_ptr<X509,decltype(&X509_free)> certificate_{nullptr,X509_free};
public:
    SigningKey public_key{};
    Fingerprint fingerprint{};
    explicit Identity(const std::uint8_t* seed);
    Bytes sign(View payload) const;
    EVP_PKEY* key() const { return signing_.get(); }
    X509* certificate() const { return certificate_.get(); }
};
bool verify_signature(View public_key, View payload, View signature);

// A bounded in-memory TLS duplex lane; no sockets, CA lookups or fallback.
class SecureChannel {
    std::unique_ptr<SSL_CTX,decltype(&SSL_CTX_free)> context_{nullptr,SSL_CTX_free};
    std::unique_ptr<SSL,decltype(&SSL_free)> session_{nullptr,SSL_free};
    std::unique_ptr<BIO,decltype(&BIO_free)> host_{nullptr,BIO_free};
    const Identity& local_;
    bool initiator_, media_, authenticated_{};
    std::size_t handshake_received_{}, handshake_sent_{};
    std::array<std::uint8_t,max_body> plaintext_{};
    void handshake();
    void authenticate();
public:
    SigningKey remote_signing{};
    Fingerprint remote_id{};
    SecureChannel(const Identity&, bool initiator, bool media = false);
    bool ready() const { return authenticated_; }
    Bytes advance();
    // Empty output means a partial handshake/control record. Borrowed output.
    View receive(View body);
    Bytes identity_confirmation() const;
    void verify_identity(View);
    void seal(MutableView wire, unsigned type, unsigned stream, View payload);
    Fingerprint channel_binding() const;
};
}
