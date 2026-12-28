#pragma once
#include "relay.h"
#include <QIODevice>
#include <QUrl>

namespace drop {
struct Remote {
    Item file;
    QUrl base;
    QString host;
    QByteArray fingerprint;
    NetworkOptions network;
    // Only for saved video previews. Validate this on the file worker.
    qint64 savedModified = -1;
    QString key() const { return host+"/"+file.id+"/"+file.sha; }
    bool operator==(const Remote&) const = default;
};

// A peer disappearing does not confirm that it revoked its shares.
enum class CatalogChange { Manifest, Offline };

// Read [first,end) into a worker-owned device without queuing a download.
bool fetchPreview(const Remote& source, QIODevice& output, qint64 first, qint64 end);
} // namespace drop
