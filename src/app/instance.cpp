#include "instance.h"
#include "controller.h"
#include <riwo/system/process.h>
#include <QApplication>
#include <QDir>
#include <QMessageBox>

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
    if (*owner==*self) return InstanceResult::Primary;

    // The second process only needs translations. Constructing a Controller
    // here would also restore shares and start discovery.
    QTranslator qtStrings, appStrings;
    Controller::installTranslations(qtStrings,appStrings);
    QMessageBox::information(nullptr,QApplication::applicationDisplayName(),
        QCoreApplication::translate("Startup","Riwo Drop 已在运行。请切换到已有窗口，或从系统托盘打开。"));
    return InstanceResult::AlreadyRunning;
}
} // namespace drop
