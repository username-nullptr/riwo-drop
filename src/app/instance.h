#pragma once
#include <QString>

namespace drop {
enum class InstanceResult { Primary, AlreadyRunning, Failed };

// Call once at startup, before opening files or starting any services.
InstanceResult startInstance(const QString& directory);
} // namespace drop
