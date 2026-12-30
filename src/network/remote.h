#pragma once
#include "share/relay.h"
#include <QIODevice>
#include <QUrl>
#include <QUuid>

namespace drop {
struct Remote {
    Item file;
    QUrl base;
    QString host;
    QByteArray fingerprint;
    NetworkOptions network;
    // Only for saved video previews. Validate this on the file worker.
    qint64 savedModified = -1;
    bool allowed() const {
        if (base.scheme()=="https") return fingerprint.size()==64;
        return !network.encryptedOnly && base.scheme()=="http" && fingerprint.isEmpty();
    }
    QString identity() const { return host+"/"+file.id; }
    QString key() const { return identity()+"/"+file.sha; }
    // One temporary node per process, shared by the player, preview and range workers.
    static const QString& accessNode() {
        static const QString node = QUuid::createUuid().toString(QUuid::Id128);
        return node;
    }
    QUrl readUrl(const QString& mode = {}) const {
        auto url = base;
        url.setPath(url.path()+"/get/"+file.id);
        url.setQuery("v="+file.sha+"&app=1&node="+accessNode()+(mode.isEmpty() ? QString{} : "&"+mode+"=1"));
        return url;
    }
    bool operator==(const Remote&) const = default;
};

// A peer disappearing does not confirm that it revoked its shares.
enum class CatalogChange { Manifest, Offline };

// Read [first,end) into a worker-owned device without queuing a download.
bool fetchPreview(const Remote& source, QIODevice& output, qint64 first, qint64 end);
} // namespace drop
