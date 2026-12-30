#include "readertracker.h"
#include <QDateTime>
#include <QJsonObject>

namespace drop {
void ReaderTracker::begin(Request request, const QString& id, Reader reader)
{
    auto& a = activity[id][reader.key()];
    reader.since = a.reader.since ? a.reader.since : QDateTime::currentMSecsSinceEpoch();
    a.reader = reader;
    a.ports.insert(reader.port);
    reading.emplace(request,Connection{id,reader});
}

bool ReaderTracker::end(Request request, Clock::time_point now)
{
    const auto it = reading.find(request);
    if (it==reading.end()) return false;
    const auto [id,reader] = it->second;
    reading.erase(it);
    auto& a = activity[id][reader.key()];
    a.ports.erase(a.ports.find(reader.port));
    if (a.ports.empty()) a.until = now+std::chrono::milliseconds(1400);
    else {
        for (const auto& [other,connection] : reading)
            if (connection.id==id && connection.reader.key()==reader.key()) {
                a.reader = connection.reader;
                break;
            }
    }
    return true;
}

void ReaderTracker::invalidate(const QString& id)
{
    std::erase_if(reading,[&](const auto& entry) { return entry.second.id==id; });
    activity.remove(id);
}

ReaderTracker::Snapshot ReaderTracker::snapshot(Clock::time_point now)
{
    Snapshot result;
    for (auto f=activity.begin(); f!=activity.end();) {
        auto& nodes = f.value();
        for (auto i=nodes.begin(); i!=nodes.end();) {
            const auto& a = i.value();
            if (a.ports.empty() && a.until<=now) { i=nodes.erase(i); continue; }
            result.cooling |= a.ports.empty();
            QJsonArray ports;
            for (auto port : a.ports)
                if (ports.isEmpty() || ports.last().toInt()!=port) ports.append(port);
            if (ports.isEmpty()) ports.append(a.reader.port);
            result.rows[f.key()].append(QJsonObject{{"ip",a.reader.ip},{"ports",ports},{"node",a.reader.node},
                {"mode",a.reader.mode},{"client",a.reader.client},{"since",a.reader.since},
                {"connections",int(a.ports.size())}});
            ++i;
        }
        if (nodes.isEmpty()) f=activity.erase(f);
        else ++f;
    }
    return result;
}
} // namespace drop
