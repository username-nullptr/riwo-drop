#pragma once
#include <QCryptographicHash>
#include <QNetworkReply>
#include <QSslCertificate>
#include <QSslConfiguration>

// Independent Qt client for exercising the Riwo server in interoperability tests.
namespace drop {
inline void verifyPeer(QNetworkReply* reply, const QByteArray& fingerprint)
{
    if (fingerprint.isEmpty()) return;
    const auto matches = [reply,fingerprint] {
        return reply->sslConfiguration().peerCertificate().digest(QCryptographicHash::Sha256).toHex()==fingerprint;
    };
    QObject::connect(reply,&QNetworkReply::encrypted,reply,[reply,matches] {
        if (!matches()) reply->abort();
    });
    // Qt can reuse an already encrypted socket without emitting encrypted().
    QObject::connect(reply,&QNetworkReply::metaDataChanged,reply,[reply,matches] {
        if (!matches()) reply->abort();
    });
    QObject::connect(reply,&QNetworkReply::sslErrors,reply,[reply,matches](const QList<QSslError>& errors) {
        if (!matches()) return;
        for (const auto& error : errors)
            if (error.error()!=QSslError::SelfSignedCertificate &&
                error.error()!=QSslError::CertificateUntrusted &&
                error.error()!=QSslError::UnableToGetLocalIssuerCertificate &&
                error.error()!=QSslError::UnableToVerifyFirstCertificate) return;
        reply->ignoreSslErrors(errors);
    });
}
} // namespace drop
