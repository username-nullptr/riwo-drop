#ifdef _WIN32
#include <windows.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Networking.Connectivity.h>
#include <wincrypt.h>
#endif
#include "platformnetwork.h"
#include <QTemporaryFile>
#include <stdexcept>

namespace drop {
#ifdef Q_OS_WIN
// Runs on the client's worker. Windows resolves static proxy settings, PAC
// and bypass rules. Riwo receives only the resulting route.
static QUrl systemProxy(const QUrl& url)
{
    using namespace winrt::Windows;
    struct Apartment {
        Apartment() { winrt::init_apartment(); }
        ~Apartment() { winrt::uninit_apartment(); }
    } apartment;
    // Each catalog refresh may be the last COM user in this process. Avoid
    // C++/WinRT's process-wide factory cache surviving apartment shutdown.
    using namespace Networking::Connectivity;
    const auto uris = winrt::try_get_activation_factory<Foundation::Uri,Foundation::IUriRuntimeClassFactory>();
    const auto network = winrt::try_get_activation_factory<NetworkInformation,INetworkInformationStatics>();
    if (!uris || !network) throw std::runtime_error("System proxy settings unavailable");
    const auto origin = url.adjusted(QUrl::RemovePath|QUrl::RemoveQuery|QUrl::RemoveFragment);
    const auto uri = uris.CreateUri(origin.toString(QUrl::FullyEncoded).toStdWString());
    const auto query = network.GetProxyConfigurationAsync(uri);
    const auto state = query.wait_for(std::chrono::seconds(3));
    if (state==Foundation::AsyncStatus::Started) {
        query.Cancel();
        throw std::runtime_error("System proxy lookup timed out");
    }
    const auto config = query.GetResults();
    const auto proxies = config.ProxyUris();
    if (!proxies.Size()) {
        if (config.CanConnectDirectly()) return {};
        throw std::runtime_error("No system proxy route");
    }
    const auto proxy = proxies.GetAt(0);
    const auto scheme = QString::fromWCharArray(proxy.SchemeName().c_str()).toLower();
    QUrl endpoint;
    endpoint.setScheme(scheme=="socks" ? "socks5" : scheme);
    endpoint.setHost(QString::fromWCharArray(proxy.Host().c_str()));
    if (proxy.Port()>0) endpoint.setPort(proxy.Port());
    return endpoint;
}

// Riwo's default TLS connector loads a CA file on Windows. Keep the bundle
// private to the updater client and discard partial exports on failure.
void exportSystemRoots(QTemporaryFile& roots)
{
    auto store = CertOpenSystemStoreW(0,L"ROOT");
    if (!store) throw std::runtime_error("Cannot open system root store");
    QByteArray bundle;
    PCCERT_CONTEXT cert = nullptr;
    while ((cert=CertEnumCertificatesInStore(store,cert))) {
        const auto der = QByteArray::fromRawData(reinterpret_cast<const char*>(cert->pbCertEncoded),cert->cbCertEncoded);
        const auto base64 = der.toBase64();
        bundle += "-----BEGIN CERTIFICATE-----\n";
        for (qsizetype i=0; i<base64.size(); i+=64) bundle += base64.mid(i,64)+'\n';
        bundle += "-----END CERTIFICATE-----\n";
    }
    CertCloseStore(store,0);
    if (bundle.isEmpty() || !roots.open() || roots.write(bundle)!=bundle.size() || !roots.flush()) {
        roots.remove();
        throw std::runtime_error("Cannot prepare system root certificates");
    }
}
#endif

Proxy proxyFor(const QUrl& url,const NetworkOptions& options)
{
    if (options.proxy=="direct") return {};
    QUrl endpoint;
    if (options.proxy=="system") {
#ifdef Q_OS_WIN
        try {
            endpoint = systemProxy(url);
        } catch (const winrt::hresult_error&) {
            throw std::runtime_error("System proxy lookup failed");
        }
        if (endpoint.isEmpty()) return {};
#else
        Q_UNUSED(url)
        return {{},true}; // Riwo handles *_proxy and no_proxy.
#endif
    } else {
        if (options.port<1 || options.port>65535) throw std::runtime_error("Invalid proxy port");
        endpoint.setScheme(options.proxy);
        endpoint.setHost(options.host);
        endpoint.setPort(options.port);
    }
    if (!endpoint.isValid() || endpoint.host().isEmpty() ||
        (endpoint.scheme()!="socks5" && endpoint.scheme()!="http"))
        throw std::runtime_error("Invalid proxy");
    return {endpoint};
}
} // namespace drop
