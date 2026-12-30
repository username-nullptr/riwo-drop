#pragma once
#include <QLocalServer>
#include <QUrl>

namespace drop {
class SingleInstance final : public QLocalServer {
    Q_OBJECT
public:
    enum Result { Primary, Forwarded, Failed };
    Result start(const QString& directory, const QList<QUrl>& files);

Q_SIGNALS:
    void activated(const QList<QUrl>& files);
};
} // namespace drop
