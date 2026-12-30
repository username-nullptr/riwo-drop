#include "traymenu.h"
#include "ui/art.h"
#include "controller.h"
#include "ui/themes.h"
#include <QCoreApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QSystemTrayIcon>

namespace drop {
TrayMenu::TrayMenu(Controller& owner) : controller(owner)
{
    setWindowFlags(windowFlags() | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
    setAttribute(Qt::WA_TranslucentBackground);
    // Reserve 12 px for the shadow and 7 px for the inner margin.
    setStyleSheet("QMenu { border: none; padding: 19px; background: transparent; }"
                  "QMenu::item { height: 40px; padding: 0 14px 0 42px; }"
                  "QMenu::separator { height: 11px; }");
    setMinimumWidth(208);
    restoreAction = addAction(QString{});
    addSeparator();
    quitAction = addAction(QString{});
    auto translate = [this] {
        restoreAction->setText(QCoreApplication::translate("Tray","显示主窗口"));
        quitAction->setText(QCoreApplication::translate("Tray","退出"));
        QFont face;
#ifdef Q_OS_WIN
        const auto lang = controller.effectiveLanguage();
        face.setFamily(lang=="zh_CN" ? "Microsoft YaHei UI" : lang=="zh_TW" ? "Microsoft JhengHei UI" :
                       lang=="ja" ? "Yu Gothic UI" : lang=="ko" ? "Malgun Gothic" : "Segoe UI");
#endif
        face.setPixelSize(14);
        setFont(face);
    };
    translate();
    connect(&controller,&Controller::languageChanged,this,translate);
    connect(&controller,&Controller::themeChanged,this,[this] { update(); });
}

void TrayMenu::attach(QSystemTrayIcon& tray)
{
#ifdef Q_OS_WIN
    // Qt Quick on Windows converts setContextMenu() to an unstyled native menu.
    connect(&tray,&QSystemTrayIcon::activated,this,[this](auto reason) {
        if (reason==QSystemTrayIcon::Context) popup(QCursor::pos());
    });
#else
    tray.setContextMenu(this);
#endif
}

void TrayMenu::mouseMoveEvent(QMouseEvent* event)
{
    const auto action = actionAt(event->pos());
    if (action && action->isEnabled() && !action->isSeparator()) setCursor(Qt::PointingHandCursor);
    else unsetCursor();
    QMenu::mouseMoveEvent(event);
}

void TrayMenu::paintEvent(QPaintEvent*)
{
    const auto& theme = *findTheme(controller.theme());
    QPainter p(this);
    drawMenuPanel(p,rect(),theme);
    p.setRenderHint(QPainter::Antialiasing);
    for (auto action : actions()) {
        const auto row = actionGeometry(action);
        if (action->isSeparator()) {
            p.fillRect(row.left()+12,row.center().y(),row.width()-24,1,theme.line);
            continue;
        }
        const bool active = action==activeAction();
        if (active) {
            p.setPen(Qt::NoPen);
            p.setBrush(theme.tint);
            p.drawRoundedRect(row,9,9);
        }
        const auto glyph = action==restoreAction ? Glyph::Laptop : Glyph::Quit;
        const QRect target(row.left()+12,row.top()+(row.height()-18)/2,18,18);
        drop::icon(glyph,active ? theme.accent : theme.muted).paint(&p,target);
        p.setPen(active ? theme.accent : theme.ink);
        p.drawText(row.adjusted(42,0,-12,0),Qt::AlignLeft | Qt::AlignVCenter,action->text());
    }
}
} // namespace drop
