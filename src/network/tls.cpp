#include "tls.h"
#include <openssl/pem.h>
#include <openssl/x509v3.h>
#include <QFile>
#include <QSslConfiguration>
#include <QSslKey>
#include <QTemporaryDir>
#include <stdexcept>

namespace drop {
namespace {
void require(bool ok)
{
    if (!ok) throw std::runtime_error("Cannot create HTTPS certificate");
}

template<class Encoder>
std::filesystem::path pem(const QString& path, Encoder encode, QByteArray* copy = nullptr)
{
    std::unique_ptr<BIO,decltype(&BIO_free)> buffer(BIO_new(BIO_s_mem()),BIO_free);
    require(buffer && encode(buffer.get())==1);
    char* bytes = nullptr;
    const auto count = BIO_get_mem_data(buffer.get(),&bytes);
    QFile file(path);
    require(count>0 && file.open(QIODevice::NewOnly|QIODevice::WriteOnly,
                                 QFile::ReadOwner|QFile::WriteOwner) &&
            file.write(bytes,count)==count && file.flush());
    if (copy) *copy = QByteArray(bytes,count);
    return file.filesystemFileName();
}
} // namespace

riwo::http::server_tls_context_ptr sessionCertificate(const QString& address, QByteArray& fingerprint,
                                                      const riwo::http::protocol_policy& protocols,
                                                      std::shared_ptr<const QSslConfiguration>* receiver)
{
    // Riwo takes PEM paths. Keep them in a private temporary directory only
    // until the server context has loaded them, never in the settings file.
    QTemporaryDir temp;
    std::unique_ptr<EVP_PKEY,decltype(&EVP_PKEY_free)> key(EVP_EC_gen("prime256v1"),EVP_PKEY_free);
    std::unique_ptr<X509,decltype(&X509_free)> cert(X509_new(),X509_free);
    require(temp.isValid() && key && cert);
    auto x = cert.get();
    auto subject = X509_get_subject_name(x);
    require(X509_set_version(x,2) && ASN1_INTEGER_set(X509_get_serialNumber(x),1) &&
            X509_gmtime_adj(X509_getm_notBefore(x),-300) && X509_gmtime_adj(X509_getm_notAfter(x),365L*86400) &&
            X509_set_pubkey(x,key.get()) &&
            X509_NAME_add_entry_by_txt(subject,"CN",MBSTRING_ASC,
                reinterpret_cast<const unsigned char*>("Riwo Drop"),-1,-1,0) &&
            X509_set_issuer_name(x,subject));
    const auto names = ("IP:"+address).toLatin1();
    std::unique_ptr<X509_EXTENSION,decltype(&X509_EXTENSION_free)> san(
        X509V3_EXT_conf_nid(nullptr,nullptr,NID_subject_alt_name,names.constData()),X509_EXTENSION_free);
    require(san && X509_add_ext(x,san.get(),-1) && X509_sign(x,key.get(),EVP_sha256())>0);
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned len = 0;
    require(X509_digest(x,EVP_sha256(),digest,&len)==1);
    fingerprint = QByteArray(reinterpret_cast<char*>(digest),len).toHex();
    riwo::http::server_tls_config config;
    config.protocols = protocols;
    QByteArray certificate, privateKey;
    config.certificate_chain_file = pem(temp.filePath("cert.pem"),[&](BIO* bio) {
        return PEM_write_bio_X509(bio,x);
    },receiver ? &certificate : nullptr);
    config.private_key_file = pem(temp.filePath("key.pem"),[&](BIO* bio) {
        return PEM_write_bio_PrivateKey(bio,key.get(),nullptr,nullptr,0,nullptr,nullptr);
    },receiver ? &privateKey : nullptr);
    if (receiver) {
        receiver->reset();
        // A browser can only reuse trust for the receiver's current HTTPS
        // certificate. Never issue an unrelated certificate for a download.
        auto ssl = std::make_shared<QSslConfiguration>(QSslConfiguration::defaultConfiguration());
        ssl->setLocalCertificate(QSslCertificate(certificate));
        ssl->setPrivateKey(QSslKey(privateKey,QSsl::Ec));
        if (!ssl->localCertificate().isNull() && !ssl->privateKey().isNull()) *receiver = std::move(ssl);
    }
    return std::make_shared<riwo::http::server_tls_context>(std::move(config));
}
} // namespace drop
