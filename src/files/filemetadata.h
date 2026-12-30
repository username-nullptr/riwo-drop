#pragma once
#include "share/relay.h"
#include <QVariantMap>

namespace drop {
// Public fields only. The caller supplies routing and ownership for its audience.
QJsonObject manifestFile(const Item& file);
QVariantMap displayFile(const Item& file);
} // namespace drop
