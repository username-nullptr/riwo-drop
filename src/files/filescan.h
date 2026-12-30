#pragma once
#include "share/relay.h"
#include "fileidentity.h"
#include <QStringDecoder>
#include <atomic>

namespace drop {
inline constexpr int webBlock = 512 * 1024;

// Inspect the stream already being copied. Keep only the header and carry
// incomplete characters between blocks, even when the BOM arrives in pieces.
class FileProbe {
    QByteArray prefix;
    QStringDecoder decoder;
    bool plain = true;
    qint64 checked = 0;

    void checkText(QByteArrayView bytes);
public:
    void append(QByteArrayView bytes);
    void classify(Item& item, bool browserNote = false);
};

struct Stamp {
    qint64 bytes = -1;
    std::filesystem::file_time_type modified{};
    FileIdentity identity;
    bool operator==(const Stamp&) const = default;
};

Stamp stamp(const QString& path);
QString diskDigest(const QString& path);
void scanFile(const std::atomic_bool& closing, Item& item, Stamp& observed, QByteArray& blocks,
              bool note, const std::shared_ptr<std::atomic_bool>& cancelled = {});
} // namespace drop
