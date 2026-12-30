#pragma once
#include "network/network.h"
#include <QByteArray>
#include <QByteArrayView>
#include <QImage>
#include <QJsonObject>
#include <QJsonArray>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>
#include <chrono>
#include <functional>
#include <memory>

namespace riwo::http { class server_tls_context; }

namespace drop {

QString safeName(QString name);
QString pathKey(const QString& path);
bool hasImageSuffix(const QString& name);
bool hasTextSuffix(const QString& name);
QString markupType(const QString& name);
QString videoTypeForName(const QString& name);
QString audioTypeForName(const QString& name);

// Only notes carry a bounded UTF-8 excerpt in the file list.
inline constexpr qsizetype noteLimit = 192;
QString noteExcerpt(QByteArrayView bytes);

struct Item {
    QString id, name, sha;
    qint64 bytes = 0;
    QString path;    // Only set for desktop shares. Never serialized to the network.
    QString source;  // Public browser label, empty for desktop shares.
    QString note;
    bool textFile = false;
    bool imageFile = false;
    QString videoType; // Empty for non-video files.
    bool onDemand = false; // Browser holds the file and serves requested ranges.
    QString audioType;
    bool pdfFile = false;
    bool missing = false; // Local source was removed while shared.
    bool versioned = false; // Remote supports version-bound reads and final HEAD.
    bool review = false; // A different file occupies a previously shared path.
    bool imageNote = false; // A screenshot stored alongside the text notes.
    QString playbackType() const { return audioType.isEmpty() ? videoType : audioType; }
    bool completeNote() const { return !note.isEmpty() && note.toUtf8().size()==bytes; }
    bool operator==(const Item&) const = default;
};

struct LanEndpoint {
    quint16 port = 0;
    QByteArray fingerprint;
    bool operator==(const LanEndpoint&) const = default;
};

// Only the web adapter is user-selected. Desktop clients use all direct networks.
struct Bindings {
    QString web, adapterId;
    QStringList lan;
};

struct LocalShare {
    QString id, path;
    QString approvedSha;
    bool operator==(const LocalShare&) const = default;
};

inline constexpr int maxFiles = 256;

struct State {
    // Local acknowledgement. File and connection events carry the last completed command.
    quint64 shareCommand = 0;
    QString address, link, adapterId;
    QString discoveryId;
    QMap<QString,LanEndpoint> lan;
    bool running() const { return !discoveryId.isEmpty(); }
    QByteArray fingerprint;
    std::chrono::steady_clock::time_point expires{};
    // Saved order, including pending restores. Only items can be served.
    QList<LocalShare> localShares;
    QList<Item> items;
    QMap<QString,QJsonArray> readers; // Private to the publisher. Never in LAN manifests.
    int clients = 0, preparing = 0, receiving = 0;
    bool uploads = false;
    // Local only. Share the active web listener's TLS identity with the
    // download worker, never with the manifest, settings or QML.
    std::shared_ptr<riwo::http::server_tls_context> receiverTls;
};

// Updates originate on one I/O thread. Post a copy to the GUI event loop.
using Observer = std::function<void(const State&, QString message, bool error)>;

struct FileEdit {
    QString id, sha, text, destination;
    QString expected; // Disk digest confirmed in the conflict dialog, or "missing".
    bool reload = false;
    bool copyNote = false;
    // The editor retains the original format even if another program replaces the file.
    QString original;
    QByteArray prefix;
    QImage image;
};
struct EditResult {
    QString status = "failed";
    QString sha;
};

class Relay {
public:
    explicit Relay(Observer observer);
    ~Relay();
    void listen(QString address, std::chrono::seconds duration, bool uploads = false,
                quint16 preferredPort = 0, bool https = false, bool http2 = true);
    void listen(Bindings bindings, std::chrono::seconds duration, bool uploads, quint16 preferredPort,
                bool https, bool http2, quint64 command = 0);
    void rebind(QString discoveryId, Bindings bindings, quint64 command = 0);
    void setMaxTransfers(int count);
    void setLimits(std::shared_ptr<Bandwidth> incoming, std::shared_ptr<Bandwidth> outgoing);
    void setHost(QString id, QString name);
    void setExternal(QJsonArray files,QJsonArray removed = {});
    void stop(quint64 command = 0);
    void setTheme(QJsonObject theme);
    void allowUploads(bool enabled);
    void restore(QList<LocalShare> files);
    void share(QString path);
    void note(QString text, QString title = "便签");
    void imageNote(QImage image, QString title);
    void saveNote(QString id, QString sha, QString text, QString destination, std::function<void(bool)> done);
    void saveEdit(FileEdit edit, std::function<void(EditResult)> done);
    void remove(QString id);
    void approve(QString id, QString sha);
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace drop
