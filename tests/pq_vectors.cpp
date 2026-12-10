#include "security.hpp"
#include <openssl/core_names.h>
#include <fstream>
#include <iostream>
#include <sstream>

namespace {
using Context=std::unique_ptr<EVP_PKEY_CTX,decltype(&EVP_PKEY_CTX_free)>;
pl::Bytes hex(const std::string& text) {
    pl::require(text.size()%2==0,"invalid fixture hex");
    pl::Bytes result;
    for(std::size_t i=0;i<text.size();i+=2) result.push_back(static_cast<std::uint8_t>(std::stoul(text.substr(i,2),nullptr,16)));
    return result;
}
pl::Key generate(const std::string& algorithm,pl::Bytes seed) {
    Context ctx(EVP_PKEY_CTX_new_from_name(nullptr,algorithm.c_str(),nullptr),EVP_PKEY_CTX_free);
    const auto* parameter=algorithm=="ML-DSA-65" ? OSSL_PKEY_PARAM_ML_DSA_SEED : OSSL_PKEY_PARAM_ML_KEM_SEED;
    OSSL_PARAM parameters[]{OSSL_PARAM_construct_octet_string(parameter,seed.data(),seed.size()),OSSL_PARAM_construct_end()};
    EVP_PKEY* raw{};
    pl::require(ctx && EVP_PKEY_keygen_init(ctx.get())==1 && EVP_PKEY_CTX_set_params(ctx.get(),parameters)==1 &&
        EVP_PKEY_generate(ctx.get(),&raw)==1,"fixture keygen failed");
    return {raw,EVP_PKEY_free};
}
pl::Key import(const std::string& algorithm,pl::Bytes public_key) {
    Context ctx(EVP_PKEY_CTX_new_from_name(nullptr,algorithm.c_str(),nullptr),EVP_PKEY_CTX_free);
    OSSL_PARAM parameters[]{OSSL_PARAM_construct_octet_string(OSSL_PKEY_PARAM_PUB_KEY,public_key.data(),public_key.size()),OSSL_PARAM_construct_end()};
    EVP_PKEY* raw{};
    pl::require(ctx && EVP_PKEY_fromdata_init(ctx.get())==1 &&
        EVP_PKEY_fromdata(ctx.get(),&raw,EVP_PKEY_PUBLIC_KEY,parameters)==1,"fixture import failed");
    return {raw,EVP_PKEY_free};
}
}
int main(int argc,char** argv) try {
    pl::require(argc==2,"fixture path required");
    std::ifstream input(argv[1]);
    pl::require(input.good(),"missing independent fixtures");
    std::string line;
    unsigned checked{};
    while(std::getline(input,line)) {
        if(line.empty() || line[0]=='#') continue;
        std::istringstream fields(line);
        std::string op,algorithm,a,b,c,d;
        fields>>op>>algorithm>>a>>b>>c>>d;
        if(op=="keygen") {
            auto key=generate(algorithm,hex(a));
            pl::Bytes public_key(algorithm=="ML-DSA-65" ? 1952 : 1184);
            std::size_t length{};
            pl::require(EVP_PKEY_get_octet_string_param(key.get(),OSSL_PKEY_PARAM_PUB_KEY,
                public_key.data(),public_key.size(),&length)==1 && length==public_key.size(),"fixture public key failed");
            pl::require(std::ranges::equal(pl::sha256(public_key),hex(b)),"independent keygen mismatch");
        } else if(op=="encap" || op=="decap") {
            auto key=op=="encap" ? import(algorithm,hex(a)) : generate(algorithm,hex(a));
            Context ctx(EVP_PKEY_CTX_new_from_pkey(nullptr,key.get(),nullptr),EVP_PKEY_CTX_free);
            std::array<std::uint8_t,32> secret{};
            std::size_t secret_size=secret.size();
            if(op=="encap") {
                auto entropy=hex(b); auto expected=hex(c); auto expected_secret=hex(d);
                OSSL_PARAM params[]{OSSL_PARAM_construct_octet_string(OSSL_KEM_PARAM_IKME,entropy.data(),entropy.size()),OSSL_PARAM_construct_end()};
                pl::Bytes ciphertext(expected.size()); std::size_t size=ciphertext.size();
                pl::require(ctx && EVP_PKEY_encapsulate_init(ctx.get(),params)==1 &&
                    EVP_PKEY_encapsulate(ctx.get(),ciphertext.data(),&size,secret.data(),&secret_size)==1 &&
                    size==expected.size() && ciphertext==expected && secret_size==secret.size() &&
                    std::ranges::equal(secret,expected_secret),"independent encapsulation mismatch");
            } else {
                auto ciphertext=hex(b), expected=hex(c);
                pl::require(ctx && EVP_PKEY_decapsulate_init(ctx.get(),nullptr)==1 &&
                    EVP_PKEY_decapsulate(ctx.get(),secret.data(),&secret_size,ciphertext.data(),ciphertext.size())==1 &&
                    secret_size==secret.size() && std::ranges::equal(secret,expected),"independent decapsulation mismatch");
                ciphertext[0]^=1; secret_size=secret.size();
                pl::require(EVP_PKEY_decapsulate(ctx.get(),secret.data(),&secret_size,ciphertext.data(),ciphertext.size())==1 &&
                    !std::ranges::equal(secret,expected),"ML-KEM implicit rejection failed");
            }
        } else if(op=="verify") {
            auto key=import(algorithm,hex(a)); auto message=hex(b), context=hex(c), signature=hex(d);
            std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)> md(EVP_MD_CTX_new(),EVP_MD_CTX_free);
            EVP_PKEY_CTX* ctx{}; int encoding=1;
            OSSL_PARAM params[]{OSSL_PARAM_construct_int(OSSL_SIGNATURE_PARAM_MESSAGE_ENCODING,&encoding),
                OSSL_PARAM_construct_octet_string(OSSL_SIGNATURE_PARAM_CONTEXT_STRING,context.data(),context.size()),OSSL_PARAM_construct_end()};
            pl::require(md && EVP_DigestVerifyInit(md.get(),&ctx,nullptr,nullptr,key.get())==1 &&
                EVP_PKEY_CTX_set_params(ctx,params)==1 &&
                EVP_DigestVerify(md.get(),signature.data(),signature.size(),message.data(),message.size())==1,"independent ML-DSA signature mismatch");
            signature[0]^=1;
            pl::require(EVP_DigestVerify(md.get(),signature.data(),signature.size(),message.data(),message.size())!=1,"altered ML-DSA signature accepted");
        } else throw pl::ProtocolError("unknown fixture operation");
        ++checked;
    }
    pl::require(checked==5,"incomplete fixture set");
    std::cout<<"5 independent PQ known-answer cases passed, including invalid signature/ciphertext checks\n";
    return 0;
} catch(const std::exception& error) { std::cerr<<error.what()<<'\n'; return 1; }
