#include "updatefiles.h"
#include <QDirIterator>
#include <QSaveFile>
#ifdef Q_OS_LINUX
#include <QRegularExpression>
#include <QTemporaryDir>
#include <filesystem>
#endif

namespace drop {
namespace {
bool allowedEntry(const QString& name,const QFileInfo& entry)
{
    if (entry.isJunction()) return false;
    if (!entry.isSymLink()) return true;
#ifdef Q_OS_LINUX
    // CPack installs e.g. lib/libriwo.core.so.2 -> libriwo.core.so.2.0.0.
    // Check the raw link, before any path normalization or link resolution.
    static const QRegularExpression soname(
        R"(\Alib/libriwo\.(core|system|crypto|http|websocket)\.so\.[0-9]+\z)");
    static const QRegularExpression version(R"(\A\.[0-9]+\.[0-9]+\z)");
    const bool tlsAlias = name=="lib/libssl.so" || name=="lib/libcrypto.so";
    if (!tlsAlias && !soname.match(name).hasMatch()) return false;
    std::error_code error;
    const auto link = std::filesystem::read_symlink(entry.filesystemFilePath(),error);
    if (error) return false;
    const auto target = QString::fromStdString(link.native());
    if (!target.startsWith(entry.fileName())) return false;
    const auto suffix = target.mid(entry.fileName().size());
    if (tlsAlias ? suffix!=".3" : !version.match(suffix).hasMatch()) return false;
    const QFileInfo library(entry.dir(),target);
    return !library.isSymLink() && library.isFile();
#else
    Q_UNUSED(name)
    return false;
#endif
}

// The portable package usually carries the same Qt and runtime DLLs as the
// installed version. Avoid replacing identical files that may still be mapped.
bool sameContents(const QString& from,const QString& to)
{
#ifdef Q_OS_LINUX
    const QFileInfo a(from), b(to);
    if (a.isSymLink() || b.isSymLink())
        return a.isSymLink() && b.isSymLink() &&
               QFileInfo(a.symLinkTarget()).fileName()==QFileInfo(b.symLinkTarget()).fileName();
#endif
    QFile src(from), dest(to);
    if (!src.open(QIODevice::ReadOnly) || !dest.open(QIODevice::ReadOnly) || src.size()!=dest.size()) return false;
    while (!src.atEnd()) {
        const auto block = src.read(256*1024);
        if (block.isEmpty() || dest.read(block.size())!=block) return false;
    }
    return dest.atEnd() && src.error()==QFile::NoError && dest.error()==QFile::NoError;
}

bool copyEntry(const QString& from,const QString& to)
{
#ifdef Q_OS_LINUX
    if (QFileInfo(from).isSymLink()) {
        std::error_code error;
        std::filesystem::copy_symlink(QFileInfo(from).filesystemFilePath(),
                                      QFileInfo(to).filesystemFilePath(),error);
        return !error;
    }
#endif
    return QFile::copy(from,to);
}

// Replace one file atomically. Never truncate the existing file on a failed write.
bool copyFile(const QString& from,const QString& to)
{
#ifdef Q_OS_LINUX
    const QFileInfo source(from), destination(to);
    if (source.isSymLink() || destination.isSymLink()) {
        // QSaveFile follows destination symlinks. Replace the directory entry
        // itself, including when restoring a relative link from the backup.
        QTemporaryDir stage(destination.absolutePath()+"/.riwodrop-XXXXXX");
        if (!stage.isValid()) return false;
        const auto temp = stage.filePath("entry");
        if (!copyEntry(from,temp)) return false;
        std::error_code error;
        std::filesystem::rename(QFileInfo(temp).filesystemFilePath(),destination.filesystemFilePath(),error);
        return !error;
    }
#endif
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
                           const std::function<bool(const QDir&)>& validate, QString* failedFile)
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
        if (!allowedEntry(name,src) || !allowedEntry(name,dest) ||
            (!src.isDir() && !src.isFile()) || (dest.exists() && src.isDir()!=dest.isDir())) {
            if (failedFile) *failedFile = name;
            return InstallResult::Restored;
        }
        if (src.isFile()) paths.append(name);
    }
    // An old translation or plugin could mask a missing file in the update.
    // Check the isolated payload after inspecting its paths, before any writes.
    if (paths.isEmpty() || !validate(payload)) return InstallResult::Restored;

    QStringList written;
    bool complete = true;
    for (const auto& path : paths) {
        const auto dest = target.filePath(path);
        const auto old = backup.filePath(path);
        const auto src = payload.filePath(path);
        const bool exists = QFileInfo::exists(dest);
        if (exists && QFileInfo(src).permissions()==QFileInfo(dest).permissions() && sameContents(src,dest)) continue;
        if (!target.mkpath(QFileInfo(path).path()) ||
            (exists && (!backup.mkpath(QFileInfo(path).path()) || !copyEntry(dest,old))) ||
            !copyFile(src,dest)) {
            complete = false;
            if (failedFile) *failedFile = path;
            break;
        }
        written.prepend(path);
    }
    if (complete && validate(target)) return InstallResult::Installed;
    bool restored = true;
    for (const auto& path : written) {
        const auto old = backup.filePath(path);
        const auto dest = target.filePath(path);
        // A backed-up relative link may be dangling until it is restored.
        const bool hadFile = QFileInfo(old).isSymLink() || QFileInfo::exists(old);
        if (hadFile ? !copyFile(old,dest) : !QFile::remove(dest)) restored = false;
    }
    return restored ? InstallResult::Restored : InstallResult::RestoreFailed;
}
}
