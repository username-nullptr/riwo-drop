#include "screenshot.h"
#include "captureoverlay.h"
#include "ui/themes.h"
#include <QCursor>
#include <QGuiApplication>
#include <QPixmap>
#include <QScreen>
#include <utility>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace drop {
namespace {
constexpr auto defaultShortcut = Qt::CTRL | Qt::SHIFT | Qt::Key_A;

bool reserved(QKeyCombination key)
{
    const QKeySequence sequence(key);
    for (auto action : {QKeySequence::New, QKeySequence::Open, QKeySequence::Save,
                        QKeySequence::SelectAll, QKeySequence::Copy, QKeySequence::Cut,
                        QKeySequence::Paste, QKeySequence::Undo, QKeySequence::Redo,
                        QKeySequence::Preferences, QKeySequence::Close, QKeySequence::Quit})
        if (QKeySequence::keyBindings(action).contains(sequence)) return true;
    return key==(Qt::CTRL | Qt::Key_P) || key==(Qt::CTRL | Qt::Key_Comma) ||
           key==(Qt::ALT | Qt::Key_F4);
}

bool valid(QKeyCombination combination)
{
    const auto key = combination.key();
    const auto mods = combination.keyboardModifiers();
    return (mods & (Qt::ControlModifier | Qt::AltModifier)) &&
           !(mods & ~(Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier)) &&
           ((key>=Qt::Key_A && key<=Qt::Key_Z) || (key>=Qt::Key_0 && key<=Qt::Key_9) ||
            (key>=Qt::Key_F1 && key<=Qt::Key_F12));
}
} // namespace

void Screenshot::setTheme(const QString& name)
{
    if (const auto palette = findTheme(name)) theme = palette;
}

Screenshot::Screenshot(const QString& saved, QVariantMap tools, QObject* parent)
    : QObject(parent), theme(findTheme("Dark")), tools(std::move(tools))
{
    this->tools.remove("active");
    this->tools.remove("ocrLanguage");
    const auto choice = QKeySequence::fromString(saved,QKeySequence::PortableText);
    const auto key = choice.count()==1 && valid(choice[0]) && !reserved(choice[0])
                     ? choice[0] : defaultShortcut;
    sequence = QKeySequence(key);
    registered = bind(key);
    if (global()) qApp->installNativeEventFilter(this);
    connect(qApp,&QGuiApplication::screenRemoved,this,[this] { finish(); });
    connect(qApp,&QGuiApplication::applicationStateChanged,this,[this](Qt::ApplicationState state) {
        if (state==Qt::ApplicationActive) return;
        // A native Save As dialog can deactivate the application that owns it.
        for (auto overlay : std::as_const(overlays))
            if (overlay->rootObject()->property("saveDialogOpen").toBool()) return;
        finish();
    });
}

void Screenshot::remember(const QString& key, const QVariant& value)
{
    if (tools.value(key)==value) return;
    tools.insert(key,value);
    Q_EMIT toolsChanged(tools);
}

Screenshot::~Screenshot()
{
    qDeleteAll(overlays);
#ifdef Q_OS_WIN
    if (hotkeyId) UnregisterHotKey(nullptr,hotkeyId);
#endif
}

bool Screenshot::global() const
{
    return QGuiApplication::platformName()=="windows";
}

bool Screenshot::bind(QKeyCombination combination)
{
#ifdef Q_OS_WIN
    if (global()) {
        const auto mods = combination.keyboardModifiers();
        const UINT flags = MOD_NOREPEAT | (mods & Qt::ControlModifier ? MOD_CONTROL : 0) |
                           (mods & Qt::AltModifier ? MOD_ALT : 0) | (mods & Qt::ShiftModifier ? MOD_SHIFT : 0);
        const auto key = combination.key();
        const UINT vk = key>=Qt::Key_F1 ? VK_F1 + key-Qt::Key_F1 : int(key);
        // Claim the replacement first. A failed registration leaves the old
        // shortcut active, with no interval in which another app could take it.
        const int next = hotkeyId==1 ? 2 : 1;
        if (!RegisterHotKey(nullptr,next,flags,vk)) return false;
        if (hotkeyId) UnregisterHotKey(nullptr,hotkeyId);
        hotkeyId = next;
    }
#else
    Q_UNUSED(combination)
#endif
    return true;
}

QString Screenshot::assign(int key, int modifiers)
{
    const QKeyCombination candidate(Qt::KeyboardModifiers::fromInt(modifiers),Qt::Key(key));
    if (reserved(candidate)) return "conflict";
    if (!valid(candidate)) return "invalid";
    if (registered && sequence[0]==candidate) return {};
    if (!bind(candidate)) return "conflict";
    registered = true;
    sequence = QKeySequence(candidate);
    Q_EMIT shortcutChanged();
    return {};
}

QString Screenshot::reset()
{
    return assign(defaultShortcut.key(),defaultShortcut.keyboardModifiers().toInt());
}

bool Screenshot::nativeEventFilter(const QByteArray&, void* message, qintptr*)
{
#ifdef Q_OS_WIN
    const auto msg = static_cast<MSG*>(message);
    if (hotkeyId && msg->message==WM_HOTKEY && !msg->hwnd && msg->wParam==WPARAM(hotkeyId)) {
        Q_EMIT activated();
        return true;
    }
#else
    Q_UNUSED(message)
#endif
    return false;
}

void Screenshot::capture()
{
    if (!overlays.isEmpty()) return;
    auto current = QGuiApplication::screenAt(QCursor::pos());
    CaptureOverlay* active = nullptr;
    for (auto screen : QGuiApplication::screens()) {
        auto frame = screen->grabWindow(0).toImage();
        if (frame.isNull()) continue;
        auto overlay = new CaptureOverlay(*this,screen,std::move(frame));
        if (!overlay->rootObject()) { delete overlay; continue; }
        overlays.append(overlay);
        if (!active || screen==current) active = overlay;
    }
    if (!active) return Q_EMIT failed();
    for (auto overlay : std::as_const(overlays)) overlay->show();
    active->requestActivate();
}

void Screenshot::annotate(const QImage& image)
{
    if (!overlays.isEmpty() || image.isNull()) return;
    auto screen = QGuiApplication::screenAt(QCursor::pos());
    if (!screen) screen = QGuiApplication::primaryScreen();
    if (!screen) return;
    auto overlay = new CaptureOverlay(*this,screen,image,true);
    if (!overlay->rootObject()) { delete overlay; return Q_EMIT failed(); }
    overlays.append(overlay);
    overlay->show();
    overlay->requestActivate();
}

void Screenshot::finish()
{
    for (auto overlay : std::exchange(overlays,{})) {
        overlay->hide();
        overlay->deleteLater();
    }
}
} // namespace drop
