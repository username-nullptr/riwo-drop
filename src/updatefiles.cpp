#include "updatefiles.h"
#include <QDirIterator>
#include <QSaveFile>

namespace drop {
namespace {
// The portable package usually carries the same Qt and runtime DLLs as the
// installed version. Avoid replacing identical files that may still be mapped.
bool sameContents(const QString& from,const QString& to)
{
    QFile src(from), dest(to);
    if (!src.open(QIODevice::ReadOnly) || !dest.open(QIODevice::ReadOnly) || src.size()!=dest.size()) return false;
    while (!src.atEnd()) {
        const auto block = src.read(256*1024);
        if (block.isEmpty() || dest.read(block.size())!=block) return false;
    }
    return dest.atEnd() && src.error()==QFile::NoError && dest.error()==QFile::NoError;
}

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
                           const std::function<bool()>& validate, QString* failedFile)
{
    if (failedFile) failedFile->clear();
    QStringList paths;
    QDirIterator it(payload.path(),QDir::AllEntries|QDir::NoDotAndDotDot|QDir::Hidden|QDir::System,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const auto name = payload.relativeFilePath(it.next());
        const auto src = it.fileInfo();
        const QFileInfo dest(target.filePath(name));
        // Inspect directories too, so no parent component can redirect a write.
        if (src.isSymLink() || dest.isSymLink() || src.isJunction() || dest.isJunction() ||
            (!src.isDir() && !src.isFile()) || (dest.exists() && src.isDir()!=dest.isDir())) {
            if (failedFile) *failedFile = name;
            return InstallResult::Restored;
        }
        if (src.isFile()) paths.append(name);
    }
    if (paths.isEmpty()) return InstallResult::Restored;

    QStringList written;
    bool complete = true;
    for (const auto& path : paths) {
        const auto dest = target.filePath(path);
        const auto old = backup.filePath(path);
        const auto src = payload.filePath(path);
        const bool exists = QFileInfo::exists(dest);
        if (exists && QFileInfo(src).permissions()==QFileInfo(dest).permissions() && sameContents(src,dest)) continue;
        if (!target.mkpath(QFileInfo(path).path()) ||
            (exists && (!backup.mkpath(QFileInfo(path).path()) || !QFile::copy(dest,old))) ||
            !copyFile(src,dest)) {
            complete = false;
            if (failedFile) *failedFile = path;
            break;
        }
        written.prepend(path);
    }
    if (complete && validate()) return InstallResult::Installed;
    bool restored = true;
    for (const auto& path : written) {
        const auto old = backup.filePath(path);
        const auto dest = target.filePath(path);
        if (QFileInfo::exists(old) ? !copyFile(old,dest) : !QFile::remove(dest)) restored = false;
    }
    return restored ? InstallResult::Restored : InstallResult::RestoreFailed;
}
}
