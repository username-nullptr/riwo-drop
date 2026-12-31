#include "network.h"
#include <QLocale>
#include <QThread>
#include <algorithm>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <fcntl.h>
#endif

namespace drop {
// A detached updater can otherwise keep the old listener alive and pass it
// back to the restarted app, where nobody accepts connections on that socket.
bool preventSocketInheritance(qintptr socket)
{
#ifdef Q_OS_WIN
    return SetHandleInformation(reinterpret_cast<HANDLE>(socket),HANDLE_FLAG_INHERIT,0);
#else
    const int flags = fcntl(int(socket),F_GETFD);
    return flags!=-1 && fcntl(int(socket),F_SETFD,flags | FD_CLOEXEC)!=-1;
#endif
}

QString formatSize(qint64 bytes)
{
    if (bytes<1024) return QString::number(bytes)+" B";
    return QLocale::c().formattedDataSize(bytes,1,QLocale::DataSizeIecFormat);
}

int maxTransferLimit()
{
    // Use the same ceiling for the UI, queue and relay throughout this run.
    static const int limit = transferLimitForCores(QThread::idealThreadCount());
    return limit;
}

void Bandwidth::set(int kib)
{
    std::lock_guard lock(mutex);
    rate = qint64(std::max(0,kib))*1024;
    next = {};
}

Bandwidth::Read Bandwidth::reserve(qint64 requested)
{
    std::lock_guard lock(mutex);
    if (!rate || !requested) return {requested,{}};
    const auto bytes = std::min(requested,rate/20);
    const auto now = Clock::now();
    // Accumulate up to 25 ms of credit to avoid one OS timer tick per
    // small socket read at high rates.
    next = std::max(next,now-std::chrono::milliseconds(25))+
           std::chrono::nanoseconds(bytes*1000000000/rate);
    return {bytes,std::max(Clock::duration::zero(),next-now)};
}
} // namespace drop
