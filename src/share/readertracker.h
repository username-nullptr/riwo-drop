#pragma once
#include <QJsonArray>
#include <QMap>
#include <chrono>
#include <map>
#include <set>

namespace drop {
// I/O thread only. Requests are opaque identities, never dereferenced.
class ReaderTracker {
public:
    using Clock = std::chrono::steady_clock;
    using Request = const void*;
    struct Reader {
        QString ip, mode, client, node;
        quint16 port = 0;
        qint64 since = 0;
        QString key() const { return ip+"/"+client+"/"+node; }
    };
    struct Snapshot {
        QMap<QString,QJsonArray> rows;
        bool cooling = false;
    };
    void begin(Request request, const QString& id, Reader reader);
    bool end(Request request, Clock::time_point now = Clock::now());
    bool contains(Request request) const { return reading.contains(request); }
    void invalidate(const QString& id);
    Snapshot snapshot(Clock::time_point now = Clock::now());
private:
    struct Connection { QString id; Reader reader; };
    // HTTP/2 streams may share a port, so keep a count for each port.
    struct Activity {
        Reader reader;
        std::multiset<quint16> ports;
        Clock::time_point until;
    };
    std::map<Request,Connection> reading;
    QMap<QString,QMap<QString,Activity>> activity;
};
} // namespace drop
