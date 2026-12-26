#pragma once
#include "relay.h"
#include <QUrl>

namespace drop {
struct Remote {
    Item file;
    QUrl base;
    QString host;
    QByteArray fingerprint;
    NetworkOptions network;
    QString key() const { return host+"/"+file.id+"/"+file.sha; }
    bool operator==(const Remote&) const = default;
};

// A peer disappearing does not confirm that it revoked its shares.
enum class CatalogChange { Manifest, Offline };

// Read a complete file into a worker-owned buffer, without queuing a download.
bool fetchPreview(const Remote& source, QByteArray& bytes);
} // namespace drop
