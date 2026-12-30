#pragma once
#include "network.h"
#include <QUrl>
class QTemporaryFile;

namespace drop {
struct Proxy {
    QUrl endpoint;
    bool environment = false;
    bool operator==(const Proxy&) const = default;
};

Proxy proxyFor(const QUrl& url,const NetworkOptions& options);
#ifdef Q_OS_WIN
void exportSystemRoots(QTemporaryFile& roots);
#endif
} // namespace drop
