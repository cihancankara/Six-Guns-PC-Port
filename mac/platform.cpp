#include "platform.hpp"
#include "posix.hpp"
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/pkcs7.h>
#include <openssl/x509.h>
#include <openssl/rsa.h>

namespace sg {
u64 elapsedRealtimeMs(){return GetTickCount64();}

namespace mac {
template<class T,auto destroy>
auto owned(T* value) {
    require(value!=nullptr,"OpenSSL allocation or decoding failure");
    return std::unique_ptr<T,decltype(destroy)>(value,destroy);
}
std::array<u8,32> hash(Bytes input){
    std::array<u8,32> result{};
    require(EVP_Digest(input.data(),input.size(),result.data(),nullptr,EVP_sha256(),nullptr)==1,"SHA256 failed");
    return result;
}
void fillRandom(std::span<u8> data){
    require(data.size()<=INT_MAX && RAND_bytes(data.data(),int(data.size()))==1,"system RNG failed");
}
string base64(string_view input){
    string text;
    for(unsigned char c:input) if(c!=' ' && c!='\r' && c!='\n' && c!='\t') text+=c;
    require(!text.empty() && text.size()<=16u<<20 && text.size()%4!=1,"base64 size");
    while(text.size()%4) text+='=';
    const int pad=text.ends_with("==")?2:text.ends_with("=")?1:0;
    require(text.find('=')>=text.size()-pad,"base64 padding");
    string out(text.size()/4*3,0);
    auto n=EVP_DecodeBlock(reinterpret_cast<u8*>(out.data()),reinterpret_cast<const u8*>(text.data()),int(text.size()));
    require(n>=pad,"base64 data");
    out.resize(n-pad);
    return out;
}
string signer(string_view encoded){
    auto ptr=reinterpret_cast<const u8*>(encoded.data());
    auto p7=owned<PKCS7,PKCS7_free>(d2i_PKCS7(nullptr,&ptr,long(encoded.size())));
    require(PKCS7_type_is_signed(p7.get()),"missing APK signed data");
    auto freeCerts=[](STACK_OF(X509)* v){sk_X509_free(v);};
    std::unique_ptr<STACK_OF(X509),decltype(freeCerts)> certs(PKCS7_get0_signers(p7.get(),nullptr,0),freeCerts);
    require(certs && sk_X509_num(certs.get())==1,"expected one APK signer");
    auto* cert=sk_X509_value(certs.get(),0);
    int n=i2d_X509(cert,nullptr);
    require(n>0,"bad signer certificate");
    string result(size_t(n),0);
    auto dst=reinterpret_cast<u8*>(result.data());
    require(i2d_X509(cert,&dst)==n,"certificate encoding");
    return result;
}
u8* mapFile(const std::filesystem::path& path,size_t size) {
    int fd=open(path.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    require(fd>=0,"cannot open input");
    struct stat info{};
    if(fstat(fd,&info) || !S_ISREG(info.st_mode) || info.st_size!=off_t(size)){
        close(fd); throw std::runtime_error("unexpected file type or size");
    }
    auto view=mmap(nullptr,size,PROT_READ,MAP_PRIVATE,fd,0);
    close(fd);
    require(view!=MAP_FAILED,"read-only mapping failed");
    return static_cast<u8*>(view);
}
}
bool verifyRsaSha256(string_view key,string_view message,string_view signature) {
    require(!key.empty() && key.size()<=8192 && signature.size()<=1024 && message.size()<=64ull<<20,"signature size");
    auto asBytes=[](string_view s){return reinterpret_cast<const u8*>(s.data());};
    auto p=asBytes(key);
    auto pub=mac::owned<EVP_PKEY,EVP_PKEY_free>(d2i_PUBKEY(nullptr,&p,long(key.size())));
    require(p==asBytes(key)+key.size() && EVP_PKEY_base_id(pub.get())==EVP_PKEY_RSA,"expected RSA public key");
    auto ctx=mac::owned<EVP_MD_CTX,EVP_MD_CTX_free>(EVP_MD_CTX_new());
    EVP_PKEY_CTX* config=nullptr;
    require(EVP_DigestVerifyInit(ctx.get(),&config,EVP_sha256(),nullptr,pub.get())==1 &&
        EVP_PKEY_CTX_set_rsa_padding(config,RSA_PKCS1_PADDING)>0,"RSA verification init failed");
    int valid=EVP_DigestVerify(ctx.get(),asBytes(signature),signature.size(),asBytes(message),message.size());
    require(valid>=0,"RSA verification error");
    return valid==1;
}
string gcmOpen(string_view key,string_view nonce,string_view input,string_view aad){
    require((key.size()==16 || key.size()==24 || key.size()==32) && nonce.size()==12 &&
            input.size()>=16 && input.size()<=64ull<<20 && aad.size()<=64ull<<20,"AES-GCM arguments");
    auto ctx=mac::owned<EVP_CIPHER_CTX,EVP_CIPHER_CTX_free>(EVP_CIPHER_CTX_new());
    auto asBytes=[](string_view s){return reinterpret_cast<const u8*>(s.data());};
    auto algo=key.size()==16?EVP_aes_128_gcm():key.size()==24?EVP_aes_192_gcm():EVP_aes_256_gcm();
    int n=0,end=0;
    string result(input.size(),0);
    auto dst=reinterpret_cast<u8*>(result.data());
    if(EVP_DecryptInit_ex(ctx.get(),algo,nullptr,asBytes(key),asBytes(nonce))!=1 ||
       (!aad.empty() && EVP_DecryptUpdate(ctx.get(),nullptr,&n,asBytes(aad),int(aad.size()))!=1) ||
       EVP_DecryptUpdate(ctx.get(),dst,&n,asBytes(input),int(input.size()-16))!=1 ||
       EVP_CIPHER_CTX_ctrl(ctx.get(),EVP_CTRL_GCM_SET_TAG,16,const_cast<char*>(input.data()+input.size()-16))!=1 ||
       EVP_DecryptFinal_ex(ctx.get(),dst+n,&end)!=1 || size_t(n+end)!=input.size()-16) {
        OPENSSL_cleanse(dst,result.size());
        throw std::runtime_error("AES-GCM authentication failed");
    }
    result.resize(n+end);return result;
}
}
