#pragma once
#include <QMenu>

class QSystemTrayIcon;

namespace drop {
class Controller;

class TrayMenu final : public QMenu {
public:
    explicit TrayMenu(Controller& controller);
    void attach(QSystemTrayIcon& tray);
    QAction* restoreAction;
    QAction* quitAction;

protected:
    void paintEvent(QPaintEvent*) override;
    void mouseMoveEvent(QMouseEvent* event) override;

private:
    Controller& controller;
};
} // namespace drop
