#include "network.h"
#include <QLocale>
#include <QNetworkAccessManager>
#include <QNetworkProxyFactory>
#include <QNetworkReply>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QThread>
#include <algorithm>

namespace drop {
QString formatSize(qint64 bytes)
{
    if (bytes<1024) return QString::number(bytes)+" B";
    return QLocale::c().formattedDataSize(bytes,1,QLocale::DataSizeIecFormat);
}

int maxTransferLimit()
{
    // Use the same ceiling for the UI, queue and relay throughout this run.
    static const int limit = transferLimitForCores(QThread::idealThreadCount());
    return limit;
}

void Bandwidth::set(int kib)
{
    std::lock_guard lock(mutex);
    rate = qint64(std::max(0,kib))*1024;
    next = {};
}

Bandwidth::Read Bandwidth::reserve(qint64 requested)
{
    std::lock_guard lock(mutex);
    if (!rate || !requested) return {requested,{}};
    const auto bytes = std::min(requested,rate/20);
    const auto now = Clock::now();
    // Accumulate up to 25 ms of credit to avoid one OS timer tick per
    // small socket read at high rates.
    next = std::max(next,now-std::chrono::milliseconds(25))+
           std::chrono::nanoseconds(bytes*1000000000/rate);
    return {bytes,std::max(Clock::duration::zero(),next-now)};
}

class SystemProxy final : public QNetworkProxyFactory {
    QList<QNetworkProxy> queryProxy(const QNetworkProxyQuery& query) override
    {
        return systemProxyForQuery(query);
    }
};

void configureProxy(QNetworkAccessManager& manager, const NetworkOptions& options)
{
    manager.clearConnectionCache();
    if (options.proxy=="system") manager.setProxyFactory(new SystemProxy);
    else if (options.proxy=="direct") manager.setProxy(QNetworkProxy::NoProxy);
    else manager.setProxy(QNetworkProxy(options.proxy=="socks5" ? QNetworkProxy::Socks5Proxy :
                                        QNetworkProxy::HttpProxy,options.host,quint16(options.port)));
}

// A LAN fingerprint binds the TLS session to this discovery response. It does
// not authenticate the UDP announcement. Never relax errors for other peers.
void verifyPeer(QNetworkReply* reply, const QByteArray& fingerprint)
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
