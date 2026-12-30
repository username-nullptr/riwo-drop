#include "instance.h"
#include <riwo/system/process.h>
#include <QDebug>
#include <QDir>

namespace drop {
InstanceResult startInstance(const QString& directory)
{
    using riwo::system::process;
    if (directory.isEmpty()) return InstanceResult::Failed;
    const auto owner = process::set_single(QDir(directory).filesystemPath(),"RiwoDrop");
    if (!owner) {
        qCritical() << "Cannot acquire RiwoDrop instance lock:" << owner.error().message().c_str();
        return InstanceResult::Failed;
    }
    const auto self = process::self_pid();
    if (!self) {
        qCritical() << "Cannot get RiwoDrop process ID:" << self.error().message().c_str();
        return InstanceResult::Failed;
    }
    return *owner==*self ? InstanceResult::Primary : InstanceResult::AlreadyRunning;
}
} // namespace drop
