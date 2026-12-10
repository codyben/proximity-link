#include "security.hpp"
#include <openssl/core_names.h>
#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/rand.h>
#include <string_view>

namespace pl {
namespace {
using DigestContext = std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)>;
using KeyContext = std::unique_ptr<EVP_PKEY_CTX,decltype(&EVP_PKEY_CTX_free)>;
View utf8(std::string_view text) {
    return {reinterpret_cast<const std::uint8_t*>(text.data()),text.size()};
}
constexpr std::size_t handshake_budget = 32*1024, certificate_budget = 8*1024;
constexpr unsigned char alpn[]{16,'p','r','o','x','i','m','i','t','y','l','i','n','k','/','2','!'};
constexpr unsigned char media_alpn[]{16,'p','r','o','x','i','m','i','t','y','l','i','n','k','/','m','2'};
int verify_credential(int valid, X509_STORE_CTX* store) {
    // Self-signed installation keys, not Web PKI. Accept no other chain error;
    // verify the signature/type again before exposing a session. Human trust
    // is an independent service policy, never inferred from this certificate.
    return X509_STORE_CTX_get_error_depth(store) == 0 &&
        (valid || X509_STORE_CTX_get_error(store) == X509_V_ERR_DEPTH_ZERO_SELF_SIGNED_CERT);
}
Key public_signing_key(View bytes) {
    if (bytes.size() != signing_key_size) return {nullptr,EVP_PKEY_free};
    KeyContext context(EVP_PKEY_CTX_new_from_name(nullptr,"ML-DSA-65",nullptr),EVP_PKEY_CTX_free);
    EVP_PKEY* key{};
    OSSL_PARAM params[]{OSSL_PARAM_construct_octet_string(OSSL_PKEY_PARAM_PUB_KEY,
        const_cast<std::uint8_t*>(bytes.data()),bytes.size()),OSSL_PARAM_construct_end()};
    if (!context || EVP_PKEY_fromdata_init(context.get()) != 1 ||
        EVP_PKEY_fromdata(context.get(),&key,EVP_PKEY_PUBLIC_KEY,params) != 1)
        return {nullptr,EVP_PKEY_free};
    return {key,EVP_PKEY_free};
}
}
void random_bytes(std::span<std::uint8_t> out) {
    require(out.size() <= 4096 && RAND_bytes(out.data(),static_cast<int>(out.size())) == 1,"secure RNG failed");
}
Fingerprint sha256(View data) {
    Fingerprint hash{};
    unsigned size{};
    require(EVP_Digest(data.data(),data.size(),hash.data(),&size,EVP_sha256(),nullptr) == 1 &&
        size == hash.size(),"SHA-256 failed");
    return hash;
}
Fingerprint identity_fingerprint(View public_key) {
    require(public_key.size() == signing_key_size,"invalid ML-DSA-65 public key");
    Bytes canonical;
    append(canonical,utf8("ProximityLink/Identity/v2/ML-DSA-65"));
    append(canonical,public_key);
    return sha256(canonical);
}
Identity::Identity(const std::uint8_t* seed) {
    std::array<std::uint8_t,64> generated{};
    if (!seed) { random_bytes(generated); seed = generated.data(); }
    constexpr std::string_view domain="ProximityLink/IdentitySeed/v2";
    std::array<std::uint8_t,domain.size()+64> material{};
    std::copy(domain.begin(),domain.end(),material.begin());
    std::copy_n(seed,64,material.begin()+domain.size());
    auto derived=sha256(material);
    OPENSSL_cleanse(material.data(),material.size());
    KeyContext context(EVP_PKEY_CTX_new_from_name(nullptr,"ML-DSA-65",nullptr),EVP_PKEY_CTX_free);
    OSSL_PARAM params[]{OSSL_PARAM_construct_octet_string(OSSL_PKEY_PARAM_ML_DSA_SEED,
        derived.data(),derived.size()),OSSL_PARAM_construct_end()};
    EVP_PKEY* key{};
    const bool created = context && EVP_PKEY_keygen_init(context.get()) == 1 &&
        EVP_PKEY_CTX_set_params(context.get(),params) == 1 && EVP_PKEY_generate(context.get(),&key) == 1;
    signing_.reset(key);
    OPENSSL_cleanse(generated.data(),generated.size());
    OPENSSL_cleanse(derived.data(),derived.size());
    std::size_t length{};
    require(created && EVP_PKEY_get_octet_string_param(key,OSSL_PKEY_PARAM_PUB_KEY,
        public_key.data(),public_key.size(),&length) == 1 && length == public_key.size(),"ML-DSA-65 initialization failed");
    fingerprint = identity_fingerprint(public_key);
    certificate_.reset(X509_new());
    auto* cert = certificate_.get();
    require(cert && X509_set_version(cert,2) == 1 && ASN1_INTEGER_set(X509_get_serialNumber(cert),2) == 1 &&
        X509_set_pubkey(cert,key) == 1 && X509_gmtime_adj(X509_getm_notBefore(cert),-86400) &&
        X509_gmtime_adj(X509_getm_notAfter(cert),315360000),"credential initialization failed");
    auto* name = X509_get_subject_name(cert);
    require(X509_NAME_add_entry_by_txt(name,"CN",MBSTRING_ASC,
        reinterpret_cast<const unsigned char*>("ProximityLink v2 installation"),-1,-1,0) == 1 &&
        X509_set_issuer_name(cert,name) == 1 && X509_sign(cert,key,nullptr) > 0,"credential signing failed");
}
Bytes Identity::sign(View payload) const {
    DigestContext context(EVP_MD_CTX_new(),EVP_MD_CTX_free);
    Bytes signature(signature_size);
    auto length = signature.size();
    require(context && EVP_DigestSignInit(context.get(),nullptr,nullptr,nullptr,signing_.get()) == 1 &&
        EVP_DigestSign(context.get(),signature.data(),&length,payload.data(),payload.size()) == 1 &&
        length == signature.size(),"ML-DSA-65 signing failed");
    return signature;
}
bool verify_signature(View public_key, View payload, View signature) {
    auto key = public_signing_key(public_key);
    DigestContext context(EVP_MD_CTX_new(),EVP_MD_CTX_free);
    return signature.size() == signature_size && key && context &&
        EVP_DigestVerifyInit(context.get(),nullptr,nullptr,nullptr,key.get()) == 1 &&
        EVP_DigestVerify(context.get(),signature.data(),signature.size(),payload.data(),payload.size()) == 1;
}
SecureChannel::SecureChannel(const Identity& local,bool initiator,bool media) : local_(local),initiator_(initiator),media_(media) {
    context_.reset(SSL_CTX_new(TLS_method()));
    auto* ctx = context_.get();
    require(ctx && SSL_CTX_set_min_proto_version(ctx,TLS1_3_VERSION) == 1 &&
        SSL_CTX_set_max_proto_version(ctx,TLS1_3_VERSION) == 1 &&
        SSL_CTX_set_ciphersuites(ctx,"TLS_AES_256_GCM_SHA384") == 1 &&
        SSL_CTX_set1_groups_list(ctx,"X25519MLKEM768") == 1 &&
        SSL_CTX_set1_sigalgs_list(ctx,"mldsa65") == 1 &&
        SSL_CTX_use_certificate(ctx,local.certificate()) == 1 &&
        SSL_CTX_use_PrivateKey(ctx,local.key()) == 1 && SSL_CTX_check_private_key(ctx) == 1 &&
        SSL_CTX_set_max_send_fragment(ctx,max_body) == 1,"TLS post-quantum profile unavailable");
    SSL_CTX_set_session_cache_mode(ctx,SSL_SESS_CACHE_OFF);
    SSL_CTX_set_num_tickets(ctx,0);
    SSL_CTX_set_max_early_data(ctx,0);
    SSL_CTX_set_options(ctx,SSL_OP_NO_TICKET | SSL_OP_NO_COMPRESSION | SSL_OP_NO_RENEGOTIATION);
    SSL_CTX_set_verify(ctx,SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT,verify_credential);
    SSL_CTX_set_verify_depth(ctx,0);
    SSL_CTX_set_max_cert_list(ctx,certificate_budget);
    // A pinned installation key is not an expiring CA authorization. Offline
    // clock changes do not grant/revoke local key trust.
    X509_VERIFY_PARAM_set_flags(SSL_CTX_get0_param(ctx),X509_V_FLAG_NO_CHECK_TIME);
    SSL_CTX_set_alpn_select_cb(ctx,[](SSL*,const unsigned char** out,unsigned char* size,
        const unsigned char* in,unsigned int length,void* context) -> int {
        const auto* expected = static_cast<SecureChannel*>(context)->media_ ? media_alpn : alpn;
        if (length != sizeof(alpn) || !std::equal(expected,expected+sizeof(alpn),in))
            return SSL_TLSEXT_ERR_ALERT_FATAL;
        *out = expected+1; *size = expected[0]; return SSL_TLSEXT_ERR_OK;
    },this);
    session_.reset(SSL_new(ctx));
    BIO *inside{}, *outside{};
    require(session_ && BIO_new_bio_pair(&inside,16*1024,&outside,16*1024) == 1,"TLS bounded BIO failed");
    host_.reset(outside);
    SSL_set_bio(session_.get(),inside,inside);
    if (initiator) {
        require(SSL_set_alpn_protos(session_.get(),media ? media_alpn : alpn,sizeof(alpn)) == 0,"TLS ALPN failed");
        SSL_set_connect_state(session_.get());
    } else SSL_set_accept_state(session_.get());
}
void SecureChannel::authenticate() {
    if (authenticated_ || !SSL_is_init_finished(session_.get())) return;
    auto* ssl = session_.get();
    const auto* group = SSL_get0_group_name(ssl);
    const unsigned char* selected{}; unsigned selected_size{};
    SSL_get0_alpn_selected(ssl,&selected,&selected_size);
    const auto* expected_alpn = media_ ? media_alpn : alpn;
    require(SSL_version(ssl) == TLS1_3_VERSION && !SSL_session_reused(ssl) && group &&
        std::string_view(group) == "X25519MLKEM768" &&
        std::string_view(SSL_get_cipher_name(ssl)) == "TLS_AES_256_GCM_SHA384" &&
        selected_size == expected_alpn[0] && std::equal(expected_alpn+1,expected_alpn+sizeof(alpn),selected),"TLS profile mismatch");
    auto* cert = SSL_get0_peer_certificate(ssl);
    Key key(cert ? X509_get_pubkey(cert) : nullptr,EVP_PKEY_free);
    std::size_t size{};
    require(cert && i2d_X509(cert,nullptr) <= static_cast<int>(certificate_budget) && key &&
        EVP_PKEY_is_a(key.get(),"ML-DSA-65") && X509_verify(cert,key.get()) == 1 &&
        EVP_PKEY_get_octet_string_param(key.get(),OSSL_PKEY_PARAM_PUB_KEY,
            remote_signing.data(),remote_signing.size(),&size) == 1 && size == remote_signing.size(),
        "TLS peer credential rejected");
    remote_id = identity_fingerprint(remote_signing);
    authenticated_ = true;
}
void SecureChannel::handshake() {
    if (authenticated_) return;
    ERR_clear_error();
    const auto result = SSL_do_handshake(session_.get());
    const auto error = result == 1 ? SSL_ERROR_NONE : SSL_get_error(session_.get(),result);
    require(error == SSL_ERROR_NONE || error == SSL_ERROR_WANT_READ || error == SSL_ERROR_WANT_WRITE,
        "TLS handshake rejected");
    authenticate();
}
Bytes SecureChannel::advance() {
    handshake();
    std::array<std::uint8_t,max_body> bytes{};
    const auto pending = BIO_ctrl_pending(host_.get());
    if (!pending) return {};
    const auto count = BIO_read(host_.get(),bytes.data(),static_cast<int>(std::min(bytes.size(),pending)));
    require(count > 0,"TLS output read failed");
    if (!authenticated_) {
        handshake_sent_ += count;
        require(handshake_sent_ <= handshake_budget,"TLS handshake output cap");
    }
    return envelope(View(bytes).first(static_cast<std::size_t>(count)));
}
View SecureChannel::receive(View body) {
    require(!body.empty() && body.size() <= max_body,"invalid TLS fragment");
    if (!authenticated_) {
        handshake_received_ += body.size();
        require(handshake_received_ <= handshake_budget,"TLS handshake input cap");
    }
    require(BIO_write(host_.get(),body.data(),static_cast<int>(body.size())) == static_cast<int>(body.size()),"TLS input cap");
    handshake();
    if (!authenticated_) return {};
    std::size_t count{};
    ERR_clear_error();
    const auto result = SSL_read_ex(session_.get(),plaintext_.data(),plaintext_.size(),&count);
    if (result != 1) {
        const auto error = SSL_get_error(session_.get(),result);
        require(error == SSL_ERROR_WANT_READ || error == SSL_ERROR_WANT_WRITE,"TLS record rejected");
        return {};
    }
    require(count >= record_header && count <= record_header+max_payload && SSL_pending(session_.get()) == 0,
        "TLS application record cap");
    return View(plaintext_).first(count);
}
Fingerprint SecureChannel::channel_binding() const {
    require(ready(),"TLS authentication incomplete");
    Fingerprint value{};
    constexpr std::string_view label = "EXPORTER-Channel-Binding";
    require(SSL_export_keying_material(session_.get(),value.data(),value.size(),label.data(),label.size(),nullptr,0,0) == 1,
        "TLS exporter failed");
    return value;
}
Bytes SecureChannel::identity_confirmation() const {
    const auto binding = channel_binding();
    Bytes body;
    put(body,2,1); put(body,initiator_ ? 1 : 2,1);
    append(body,local_.fingerprint); append(body,binding);
    return body;
}
void SecureChannel::verify_identity(View body) {
    require(ready() && body.size() == 66,"invalid identity confirmation");
    Reader r{body};
    require(r.number(1) == 2 && r.number(1) == (initiator_ ? 2u : 1u) &&
        r.array<32>() == remote_id && r.array<32>() == channel_binding(),"TLS identity binding mismatch");
}
void SecureChannel::seal(MutableView wire,unsigned type,unsigned stream,View payload) {
    require(ready() && payload.size() <= max_payload && !BIO_ctrl_pending(host_.get()),"TLS output not ready");
    const auto length = record_header+payload.size(), ciphertext = length+secure_overhead;
    require(wire.size() == wire_prefix+ciphertext,"invalid TLS record size");
    std::array<std::uint8_t,max_body> clear{};
    encode_record(MutableView(clear).first(length),type,stream,payload);
    std::size_t written{};
    require(SSL_write_ex(session_.get(),clear.data(),length,&written) == 1 && written == length &&
        BIO_ctrl_pending(host_.get()) == ciphertext,"TLS write failed");
    PacketWriter out(wire); out.put(ciphertext,wire_prefix);
    const auto body = out.take(ciphertext);
    require(BIO_read(host_.get(),body.data(),static_cast<int>(body.size())) == static_cast<int>(body.size()),"TLS record output failed");
}
}
