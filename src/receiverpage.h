#pragma once
#include <QByteArray>
#include <QStringList>

namespace drop {
// The same script list drives the HTTP response and the installed runtime check.
QStringList receiverFiles();
QByteArray receiverPage();
} // namespace drop
