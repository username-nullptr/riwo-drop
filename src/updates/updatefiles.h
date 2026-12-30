#pragma once
#include <QDir>
#include <functional>

namespace drop {
enum class InstallResult { Installed, Restored, RestoreFailed };
InstallResult replaceFiles(const QDir& payload, const QDir& target, const QDir& backup,
                           const std::function<bool(const QDir&)>& validate, QString* failedFile = nullptr);
}
