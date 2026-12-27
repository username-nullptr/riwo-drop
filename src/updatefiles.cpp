#include "updatefiles.h"
#include <QDirIterator>
#include <QSaveFile>

namespace drop {
namespace {
// Replace one file atomically. Never truncate the existing file on a failed write.
bool copyFile(const QString& from,const QString& to)
{
    QFile src(from);
    QSaveFile dest(to);
    if (!src.open(QIODevice::ReadOnly) || !dest.open(QIODevice::WriteOnly)) return false;
    while (!src.atEnd()) {
        const auto data = src.read(256*1024);
        if (data.isEmpty() || dest.write(data)!=data.size()) return false;
    }
#ifndef Q_OS_WIN
    if (!dest.setPermissions(src.permissions())) return false;
#endif
    return src.error()==QFile::NoError && dest.commit();
}
}

InstallResult replaceFiles(const QDir& payload, const QDir& target, const QDir& backup,
                           const std::function<bool()>& validate)
{
    QStringList paths;
    QDirIterator it(payload.path(),QDir::AllEntries|QDir::NoDotAndDotDot|QDir::Hidden|QDir::System,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const auto name = payload.relativeFilePath(it.next());
        const auto src = it.fileInfo();
        const QFileInfo dest(target.filePath(name));
        // Inspect directories too, so no parent component can redirect a write.
        if (src.isSymLink() || dest.isSymLink() || src.isJunction() || dest.isJunction() ||
            (!src.isDir() && !src.isFile()) || (dest.exists() && src.isDir()!=dest.isDir()))
            return InstallResult::Restored;
        if (src.isFile()) paths.append(name);
    }
    if (paths.isEmpty()) return InstallResult::Restored;

    QStringList written;
    for (const auto& path : paths) {
        const auto dest = target.filePath(path);
        const auto old = backup.filePath(path);
        if (!target.mkpath(QFileInfo(path).path())) break;
        if (QFileInfo::exists(dest) && (!backup.mkpath(QFileInfo(path).path()) || !QFile::copy(dest,old))) break;
        if (!copyFile(payload.filePath(path),dest)) break;
        written.prepend(path);
    }
    if (written.size()==paths.size() && validate()) return InstallResult::Installed;
    bool restored = true;
    for (const auto& path : written) {
        const auto old = backup.filePath(path);
        const auto dest = target.filePath(path);
        if (QFileInfo::exists(old) ? !copyFile(old,dest) : !QFile::remove(dest)) restored = false;
    }
    return restored ? InstallResult::Restored : InstallResult::RestoreFailed;
}
}
