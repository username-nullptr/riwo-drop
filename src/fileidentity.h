#pragma once
#include <QFile>
#include <QFileInfo>
#include <filesystem>
#ifdef Q_OS_WIN
#include <winsock2.h>
#include <qt_windows.h>
#else
#include <sys/stat.h>
#endif

namespace drop {
// A path can outlive a file. Identity detects atomic replacements, and the
// change timestamp catches in-place writes that preserve size and mtime.
struct FileIdentity {
    quint64 volume = 0, index = 0, birth = 0, changed = 0;
    bool operator==(const FileIdentity&) const = default;
    bool sameFile(const FileIdentity& other) const {
        return volume==other.volume && index==other.index && birth==other.birth;
    }
    QString key() const {
        return QStringLiteral("%1/%2/%3/%4").arg(volume).arg(index).arg(birth).arg(changed);
    }
};

inline FileIdentity fileIdentity(const QString& path)
{
#ifdef Q_OS_WIN
    const auto native = QFileInfo(path).filesystemFilePath();
    auto h = CreateFileW(native.c_str(),FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr);
    if (h==INVALID_HANDLE_VALUE) return {};
    BY_HANDLE_FILE_INFORMATION info{};
    FILE_BASIC_INFO times{};
    const bool ok = GetFileInformationByHandle(h,&info);
    GetFileInformationByHandleEx(h,FileBasicInfo,&times,sizeof(times));
    CloseHandle(h);
    if (!ok) return {};
    return {info.dwVolumeSerialNumber,(quint64(info.nFileIndexHigh)<<32)|info.nFileIndexLow,
        quint64(times.CreationTime.QuadPart),quint64(times.ChangeTime.QuadPart)};
#else
    struct stat info{};
    if (::stat(QFile::encodeName(path).constData(),&info)) return {};
#ifdef Q_OS_MACOS
    const auto time = info.st_ctimespec;
#else
    const auto time = info.st_ctim;
#endif
    return {quint64(info.st_dev),quint64(info.st_ino),0,quint64(time.tv_sec)*1000000000+time.tv_nsec};
#endif
}
} // namespace drop
