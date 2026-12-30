#pragma once
#include <QByteArray>
#include <QString>
#include <chrono>
#include <memory>
#include <mutex>

class QNetworkAccessManager;
class QNetworkReply;

namespace drop {
inline constexpr int defaultTransfers = 3;
// File I/O can overlap. Keep the previous eight slots on small machines,
// but bound the cost of four simultaneous 2 MiB ranges per large file.
constexpr int transferLimitForCores(int cores)
{
    return 2*qBound(4,cores,32);
}
int maxTransferLimit();
QString formatSize(qint64 bytes);

// All readers in the same direction share one clock. Reserve at most 50 ms
// per read, so changing a limit or cancelling a transfer stays responsive.
class Bandwidth {
    using Clock = std::chrono::steady_clock;
    std::mutex mutex;
    qint64 rate = 0;
    Clock::time_point next{};
public:
    void set(int kib);
    struct Read { qint64 bytes; Clock::duration wait; };
    Read reserve(qint64 requested);
};

struct NetworkOptions {
    QString proxy = "system";
    QString host;
    int port = 8080;
    std::shared_ptr<Bandwidth> download;
    bool operator==(const NetworkOptions&) const = default;
};
void configureProxy(QNetworkAccessManager&, const NetworkOptions&);
void verifyPeer(QNetworkReply*, const QByteArray& fingerprint);
} // namespace drop
