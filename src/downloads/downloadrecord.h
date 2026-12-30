#pragma once
#include "network/remote.h"
#include <QVariantMap>

namespace drop {
struct DownloadRecord {
    Item file;
    QString key, identity;
    qint64 modified = -1;
    QString recordId, localState; // Only valid for this process.

    static DownloadRecord saved(const Remote& remote, const QString& path);
    static DownloadRecord restore(const QJsonObject& data);
    QJsonObject settings() const;
    QVariantMap display() const;
    bool operator==(const DownloadRecord&) const = default;
};
} // namespace drop
