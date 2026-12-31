#include "files/filemetadata.h"
#include "controller.h"
#include "ui/art.h"
#include "ui/languages.h"
#include "preview/preview.h"
#include "preview/previewrender.h"
#include "capture/screenshot.h"
#include "preview/videoplayback.h"
#include "ui/themes.h"
#include <riwo/core/global.h>
#include <asio/version.hpp>
#include <QFile>
#include <QClipboard>
#include <QDir>
#include <QGuiApplication>
#include <QJsonObject>
#include <QLibraryInfo>
#include <QLocale>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUuid>
#include <QTime>
#include <QTouchEvent>
#include <QWheelEvent>
#include <QWindow>
#include <algorithm>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <commctrl.h>
#include <dwmapi.h>
#endif

namespace drop {
namespace {
#ifdef Q_OS_WIN
// A 0.1.x portable update erased the active share during shutdown. Only
// resume when the previous process owned the saved web port on one adapter.
const nearby::Network* legacyShare(const QSettings& prefs, const QList<nearby::Network>& networks)
{
    const auto name = qEnvironmentVariable("RIWODROP_RESUME_FILE");
    if (name.isEmpty()) return nullptr;
    qunsetenv("RIWODROP_RESUME_FILE");
    static const QRegularExpression pattern(R"(^\.riwodrop-resume-[a-zA-Z0-9]{12}\z)");
    if (!pattern.match(name).hasMatch()) return nullptr;
    QFile file(QDir(QCoreApplication::applicationDirPath()).filePath(name));
    if (QFileInfo(file).isSymLink() || !file.open(QIODevice::ReadOnly)) return nullptr;
    const auto listeners = file.read(64*1024);
    const bool complete = file.atEnd() && file.error()==QFile::NoError;
    if (!file.remove() || !complete) return nullptr;
    // 0.1.x clears the active keys on update but leaves picker history
    // from earlier runs untouched. History says nothing about this session.
    if (prefs.contains("share/address") || prefs.contains("share/adapter")) return nullptr;
    const auto port = prefs.value("share/port").toUInt();
    if (port<1024 || port>65535) return nullptr;
    const auto suffix = ":"+QByteArray::number(port);
    QByteArray address;
    for (const auto& endpoint : listeners.split(',')) {
        if (!endpoint.endsWith(suffix)) continue;
        if (!address.isEmpty()) return nullptr;
        address = endpoint.chopped(suffix.size());
    }
    const nearby::Network* match = nullptr;
    for (const auto& net : networks) {
        if (QByteArray::number(net.ip.to_uint())!=address) continue;
        if (match) return nullptr;
        match = &net;
    }
    return match;
}

// Handle the shell command before Windows hides the surface. A visibility
// notification is too late, and sent commands can bypass Qt's event filters.
LRESULT CALLBACK taskbarCommand(HWND hwnd, UINT message, WPARAM command, LPARAM param,
                                UINT_PTR id, DWORD_PTR data)
{
    if (message==WM_NCDESTROY) RemoveWindowSubclass(hwnd,taskbarCommand,id);
    // Windows can paint the minimized caption into the layered surface on
    // deactivation. The entire frame, including its active state, is drawn by QML.
    if (message==WM_NCACTIVATE) return TRUE;
    if (message==WM_NCPAINT) return 0;
    if (message==WM_SYSCOMMAND && (command & 0xfff0)==SC_MINIMIZE && !IsIconic(hwnd)) {
        auto window = reinterpret_cast<QWindow*>(data);
        if (window->isVisible() && QMetaObject::invokeMethod(window,"minimizeToTaskbar")) return 0;
    }
    return DefSubclassProc(hwnd,message,command,param);
}
#endif

bool supportedLanguage(const QString& code)
{
    return std::ranges::find(languages,code,&Language::code)!=languages.end();
}
QString savedLanguage(const QSettings& prefs)
{
    const auto code = prefs.value("ui/language").toString();
    return code=="system" || supportedLanguage(code) ? code : QStringLiteral("zh_CN");
}

void installTranslations(QTranslator& qtStrings, QTranslator& appStrings, const QString& code)
{
    const auto deployed = QCoreApplication::applicationDirPath()+"/translations";
    if (code!="en" && (qtStrings.load("qt_"+code,deployed) ||
        qtStrings.load("qtbase_"+code,QLibraryInfo::path(QLibraryInfo::TranslationsPath))))
        QCoreApplication::installTranslator(&qtStrings);
    if (code!="zh_CN" && appStrings.load(":/i18n/drop_"+code+".qm"))
        QCoreApplication::installTranslator(&appStrings);
}

const Theme& savedTheme(const QSettings& prefs)
{
    const auto theme = findTheme(prefs.value("ui/theme").toString());
    return theme ? *theme : *findTheme("Dark");
}

const QStringList closeActions{"quit","tray"};
constexpr int maxMinutes = 9999*24*60;

bool screenContact(const QPointingDevice* device)
{
    if (!device || !QInputDevice::devices().contains(device)) return false;
    if (device->type()==QInputDevice::DeviceType::TouchScreen) return true;
#ifdef Q_OS_WIN
    // Qt 6.5's Windows plugin labels external-only touch displays as TouchPad.
    // It delivers real trackpad gestures as mouse and wheel events instead.
    if (device->type()==QInputDevice::DeviceType::TouchPad && QGuiApplication::platformName()=="windows") {
        const int flags = GetSystemMetrics(SM_DIGITIZER);
        return (flags & NID_EXTERNAL_TOUCH) && !(flags & NID_INTEGRATED_TOUCH);
    }
#endif
    return false;
}

QString loginCommand()
{
    return '"' + QDir::toNativeSeparators(QCoreApplication::applicationFilePath()) + '"';
}

QVariantMap palette(const Theme& t)
{
    const auto scene = t.scene==Scene::Day ? "day" : t.scene==Scene::Dusk ? "dusk" : "night";
    QVariantMap colors{{"scene",scene},{"dark",t.dark()},{"base",t.base},{"panel",t.panel},{"field",t.field},
                       {"line",t.line},{"border",t.border},{"tint",t.tint},{"hover",t.hover},
                       {"ink",t.ink},{"text",t.text},{"muted",t.muted},{"accent",t.accent},
                       {"focus",t.focus},{"brand",t.brand}};
    auto addProtection = [&](const QString& level, const ProtectionColors& button) {
        const auto& fill = button.fill;
        colors.insert(level+"Fill",fill);
        colors.insert(level+"Ink",button.ink);
        colors.insert(level+"Hover",t.dark() ? fill.lighter(110) : fill.darker(109));
        // Bright buttons need a stronger outline on pastel panels and selected rows.
        colors.insert(level+"Border",t.dark() ? fill.lighter(108) :
                      fill.darker(button.ink.lightness()<128 ? 165 : 112));
    };
    addProtection("notice",t.notice);
    addProtection("warning",t.warning);
    addProtection("danger",t.danger);
    return colors;
}

QJsonObject webTheme(const QString& name)
{
    auto colors = QJsonObject::fromVariantMap(palette(*findTheme(name)));
    colors.insert("name",name);
    return colors;
}

QString translatedEvent(const QString& message)
{
    const auto split = message.indexOf(" · ");
    const auto translated = QCoreApplication::translate("Relay",message.left(split).toUtf8().constData());
    return split<0 ? translated : translated+message.mid(split);
}

} // namespace

Controller::Controller(nearby::Config network, QSettings* loginItems)
    : loginItems(loginItems), catalog(std::move(network)),
      relay([this](const State& snapshot,const QString& message,bool error) {
        QMetaObject::invokeMethod(this,[this,snapshot,message,error] {
            update(snapshot,message,error);
        },Qt::QueuedConnection);
    })
{
    prefs.setFallbacksEnabled(false);
    options.download = std::make_shared<Bandwidth>();
    limit = prefs.value("network/limit",0).toInt();
    if (limit<0 || limit>10000000) limit = 0;
    options.download->set(limit);
    outgoingLimit->set(limit);
    relay.setLimits(options.download,outgoingLimit);
    const int savedTransfers = prefs.value("network/maxTransfers",defaultTransfers).toInt();
    downloads.setMaxTransfers(std::min(savedTransfers,downloads.transferLimit()));
    relay.setMaxTransfers(downloads.maxTransfers());
    connect(&downloads,&Downloads::maxTransfersChanged,this,[this] {
        persist("network/maxTransfers",downloads.maxTransfers());
        relay.setMaxTransfers(downloads.maxTransfers());
    });
    secure = prefs.value("network/https",false).toBool();
    options.encryptedOnly = secure;
    catalog.setNetwork(options);
    allowHttp2 = prefs.value("network/http2",true).toBool();
    const auto proxyConfig = prefs.value("network/proxy").toMap();
    if (!proxyConfig.isEmpty())
        setProxy(proxyConfig["mode"].toString(),proxyConfig["host"].toString(),proxyConfig["port"].toInt());
    hostId = prefs.value("share/host").toString();
    if (hostId.isEmpty()) {
        hostId = QUuid::createUuid().toString(QUuid::Id128);
        persist("share/host",hostId);
    }
    relay.setHost(hostId,localName());
    restoreShares();
    themeName = savedTheme(prefs).name;
    relay.setTheme(webTheme(themeName));
    systemLanguage = matchLanguage(QLocale::system().uiLanguages());
    locale = savedLanguage(prefs);
    renderMarkupFirst = prefs.value("ui/renderByDefault",true).toBool();
    refreshCloseAction();
    refreshAutoStart();
    bool validDuration = false;
    const int duration = prefs.value("share/minutes",30).toInt(&validDuration);
    if (validDuration && duration>=0 && duration<=maxMinutes) minutes = duration;
    const auto preferred = prefs.value("download/default").toString();
    const auto last = prefs.value("download/last").toString();
    downloads.setDefaultFolder(QUrl::fromLocalFile(preferred));
    downloads.chooseFolder(QUrl::fromLocalFile(last));
    if (!preferred.isEmpty() && downloads.defaultFolder().toLocalFile()!=preferred)
        prefs.remove("download/default");
    if (!last.isEmpty() && downloads.folder().toLocalFile()!=last)
        prefs.remove("download/last");
    connect(&downloads,&Downloads::defaultFolderChanged,this,[this] {
        persist("download/default",downloads.defaultFolder().toLocalFile());
    });
    connect(&downloads,&Downloads::folderChanged,this,[this] {
        persist("download/last",downloads.folder().toLocalFile());
    });
    translate();
    connect(&updates,&Updates::automaticChanged,this,&Controller::savedChanged);
    connect(&updates,&Updates::previewsChanged,this,&Controller::savedChanged);
    connect(&updates,&Updates::newVersion,this,[this](const QString& version) {
        Q_EMIT updateAvailable(QCoreApplication::translate("UpdateSheet","发现新版本 %1").arg(version));
    });
    connect(&clock,&QTimer::timeout,this,&Controller::tick);
    connect(&catalog,&NearbyCatalog::interfacesChecked,this,[this](bool changed) {
        if (changed) Q_EMIT addressesChanged();
        if (shareBusy()) return;
        if (!restoreAddress.isEmpty()) {
            if (listen(restoreAddress,restoreAdapter)) {
                restoreAddress.clear();
                restoreAdapter.clear();
            }
        } else if (state.running()) {
            const auto next = bindings(state.address,state.adapterId);
            if (changed || next.web!=(state.link.isEmpty() ? QString{} : state.address) ||
                state.lan.keys()!=next.lan) relay.rebind(state.discoveryId,next);
            const auto count = catalog.advertisedCount();
            if (changed || count!=state.lan.size()) catalog.advertise(state);
            if (count!=catalog.advertisedCount()) changed = true;
        }
        if (changed) Q_EMIT sessionChanged();
    });
    connect(&catalog,&NearbyCatalog::filesChanged,this,&Controller::merge);
    connect(&downloads,&Downloads::saved,this,[this](const QString& name) {
        addEvent(QT_TRANSLATE_NOOP("Relay","已下载") " · " + name);
    });
    connect(&downloads,&Downloads::failed,this,[this](const QString& message) {
        addEvent(message);
        Q_EMIT notice(message,true);
    });
    catalog.start(hostId);
    clock.start(500);
#ifdef Q_OS_WIN
    if (const auto* previous = legacyShare(prefs,catalog.networks())) {
        listen(previous->address(),previous->id);
        return;
    }
#endif
    // A legacy "all" setting does not identify a network the user chose.
    const auto address = prefs.value("share/address").toString();
    const auto adapter = prefs.value("share/adapter").toString();
    if (!address.isEmpty()) {
        asio::error_code error;
        const auto ip = asio::ip::make_address_v4(address.toStdString(),error);
        if (error) {
            prefs.remove("share/address");
            prefs.remove("share/adapter");
        } else if (!listen(address,adapter)) {
            if (ip.is_loopback() && adapter.isEmpty()) {
                prefs.remove("share/address");
            } else {
                restoreAddress = address;
                restoreAdapter = adapter;
            }
        }
    }
}

QVariantMap Controller::versions() const
{
    return {{"app",QStringLiteral(DROP_VERSION)},{"qt",QString::fromLatin1(qVersion())},
            {"qtBuild",QStringLiteral(QT_VERSION_STR)},
            {"riwo",QString::fromLatin1(riwo::version_string())},
            {"asio",QString("%1.%2.%3").arg(ASIO_VERSION/100000)
                .arg(ASIO_VERSION/100%1000).arg(ASIO_VERSION%100)}};
}

QString Controller::renderMarkup(const QString& source, const QString& type, const QFont& font,
                                 const QColor& linkColor) const
{
    if (type!="markdown" && type!="html") return {};
    OfflineDocument doc;
    doc.load(source,type,font,linkColor);
    auto html = doc.toHtml();
    if (type=="html") {
        // Qt preserves image URLs on exported body, table and cell backgrounds.
        static const QRegularExpression background(R"re( background="[^"]*")re");
        html.remove(background);
    }
    return html;
}

QString Controller::licenseText(const QString& name) const
{
    QFile file(":/licenses/"+name+".txt");
    if (name.contains('/') || name.contains('\\') || !file.open(QIODevice::ReadOnly|QIODevice::Text)) return {};
    return QString::fromUtf8(file.readAll());
}

void Controller::loadStartup(QQmlApplicationEngine& engine)
{
    // Constructing a Controller in the secondary process would restore shares and start discovery.
    QSettings settings(QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop");
    settings.setFallbacksEnabled(false);
    auto language = savedLanguage(settings);
    if (language=="system") language = matchLanguage(QLocale::system().uiLanguages());
    auto qt = new QTranslator(&engine);
    auto app = new QTranslator(&engine);
    installTranslations(*qt,*app,language);

    const auto& theme = savedTheme(settings);
    engine.addImageProvider("art",new Artwork);
    engine.rootContext()->setContextProperty("bridge",QVariantMap{
        {"theme",theme.name},{"palettes",QVariantMap{{theme.name,palette(theme)}}},{"effectiveLanguage",language}
    });
    engine.load(QUrl("qrc:/qml/Startup.qml"));
}

void Controller::load(QQmlApplicationEngine& engine)
{
    QCoreApplication::setApplicationVersion(QStringLiteral(DROP_VERSION));
    engine.addImageProvider("art",new Artwork);
    auto preview = new Preview(*this);
    engine.addImageProvider("preview",preview);
    engine.rootContext()->setContextProperty("filePreview",preview);
    engine.rootContext()->setContextProperty("videoPlayback",new VideoPlayback(*this,&engine));
    auto screenshot = new Screenshot(prefs.value("ui/screenshotShortcut").toString(),
                                     prefs.value("ui/screenshotTools").toMap(),&engine);
    screenshot->setTheme(themeName);
    connect(this,&Controller::themeChanged,screenshot,[this,screenshot] { screenshot->setTheme(themeName); });
    connect(preview,&Preview::annotateRequested,screenshot,&Screenshot::annotate);
    connect(screenshot,&Screenshot::annotated,preview,&Preview::applyAnnotation);
    connect(screenshot,&Screenshot::shareRequested,this,[this](const QImage& image) {
        Q_EMIT tabRequested(0);
        relay.imageNote(image,Screenshot::tr("截图"));
    });
    connect(screenshot,&Screenshot::textShareRequested,this,&Controller::note);
    connect(screenshot,&Screenshot::shortcutChanged,this,[this,screenshot] {
        persist("ui/screenshotShortcut",screenshot->shortcut());
    });
    connect(screenshot,&Screenshot::toolsChanged,this,[this](const QVariantMap& tools) {
        persist("ui/screenshotTools",tools);
    });
    engine.rootContext()->setContextProperty("screenshot",screenshot);
    engine.rootContext()->setContextProperty("bridge",this);
    engine.rootContext()->setContextProperty("downloads",&downloads);
    engine.rootContext()->setContextProperty("updater",&updates);
    connect(this,&Controller::languageChanged,&engine,&QQmlEngine::retranslate);
    engine.load(QUrl("qrc:/qml/Main.qml"));
    auto window = qobject_cast<QWindow*>(engine.rootObjects().value(0));
    if (!window) return;
    window->installEventFilter(this);
#ifdef Q_OS_WIN
    if (QGuiApplication::platformName()=="windows") {
        const auto hwnd = reinterpret_cast<HWND>(window->winId());
        SetWindowSubclass(hwnd,taskbarCommand,0,reinterpret_cast<DWORD_PTR>(window));
        // QML animates this frameless window. A second DWM transition can
        // briefly stretch the old maximized surface across the restored bounds.
        const BOOL disableTransitions = TRUE;
        DwmSetWindowAttribute(hwnd,DWMWA_TRANSITIONS_FORCEDISABLED,&disableTransitions,sizeof(disableTransitions));
    }
#endif
}

void Controller::startUpdates()
{
    updates.start();
    if (prefs.value("updates/failed").toBool()) {
        auto reason = prefs.value("updates/failureReason").toString();
        auto detail = prefs.value("updates/failureDetail").toString();
        prefs.remove("updates/failed");
        prefs.remove("updates/failureReason");
        prefs.remove("updates/failureDetail");
        prefs.sync();
        if (reason.isEmpty()) {
            if (const auto pid = Updates::otherInstance()) {
                reason = "busy";
                detail = QString::number(pid);
            }
        }
        QTimer::singleShot(1000,this,[this,reason,detail] { Q_EMIT installFailed(reason,detail); });
    }
}

void Controller::installUpdate(Updates& installer,bool restart)
{
    if (!restart) {
        installer.installOnExit();
        return;
    }
    const auto progress = downloads.progress();
    if (progress["busy"].toBool() || progress["waiting"].toBool()) return;
    // Normal shutdown closes the listeners without cancelling share restoration.
    if (installer.launch()) QCoreApplication::exit(0);
}

// Choose the input mode before Qt Quick delivers the press to a Flickable.
// A touchpad or a mouse on a hybrid machine must not enable finger swipes.
bool Controller::eventFilter(QObject*, QEvent* event)
{
    if (event->type()==QEvent::LocaleChange) {
        const auto next = matchLanguage(QLocale::system().uiLanguages());
        if (next!=systemLanguage) {
            systemLanguage = next;
            Q_EMIT systemLanguageChanged();
            if (locale=="system") translate();
        }
        return false;
    }
    const bool begin = event->type()==QEvent::TouchBegin;
    const bool touch = begin && screenContact(static_cast<QTouchEvent*>(event)->pointingDevice());
    if (event->type()==QEvent::MouseButtonPress || event->type()==QEvent::MouseButtonDblClick) {
        // Windows and Qt can both send a companion mouse press for a touch.
        const auto source = static_cast<QMouseEvent*>(event)->source();
        if (source==Qt::MouseEventSynthesizedByQt || source==Qt::MouseEventSynthesizedBySystem)
            return false;
    } else if (!begin && event->type()!=QEvent::Wheel && event->type()!=QEvent::TouchCancel &&
               event->type()!=QEvent::TabletPress) {
        return false;
    }
    if (touchInput!=touch) {
        touchInput = touch;
        Q_EMIT touchInputChanged();
    }
    if (begin && !touch) {
        event->ignore();
        return true;
    }
    // Also cover wheel events over native control internals or scroll thumbs.
    if (event->type()==QEvent::Wheel && static_cast<QWheelEvent*>(event)->phase()==Qt::ScrollMomentum) {
        event->accept();
        return true;
    }
    return false;
}

QString Controller::matchLanguage(const QStringList& preferences)
{
    for (const auto& tag : preferences) {
        const QLocale candidate(tag);
        if (candidate.language()==QLocale::Chinese)
            return candidate.script()==QLocale::TraditionalHanScript ? "zh_TW" : "zh_CN";
        if (candidate.language()==QLocale::Portuguese) return "pt_BR";
        const auto code = candidate.name().section('_',0,0);
        if (supportedLanguage(code)) return code;
    }
    return "en";
}

QVariantList Controller::languageOptions() const
{
    QVariantList result;
    QString detected;
    for (const auto& language : languages) {
        if (language.code==systemLanguage) detected = language.name;
        result.append(QVariantMap{{"code",language.code},{"name",language.name}});
    }
    result.prepend(QVariantMap{{"code","system"},{"name",detected}});
    return result;
}

void Controller::translate()
{
    QCoreApplication::removeTranslator(&appStrings);
    QCoreApplication::removeTranslator(&qtStrings);
    installTranslations(qtStrings,appStrings,effectiveLanguage());
    Q_EMIT languageChanged();
    Q_EMIT historyChanged();
    Q_EMIT tick();
}

void Controller::persist(const QString& key, const QVariant& value)
{
    // Another running window may have changed unrelated settings.
    prefs.setValue(key,value);
    prefs.sync();
    Q_EMIT savedChanged();
}

QVariantMap Controller::palettes() const
{
    QVariantMap result;
    for (const auto& t : themes) result.insert(t.name,palette(t));
    return result;
}

void Controller::setTheme(const QString& name)
{
    if (name==themeName || !findTheme(name)) return;
    themeName = name;
    relay.setTheme(webTheme(themeName));
    persist("ui/theme",themeName);
    Q_EMIT themeChanged();
}

void Controller::setLanguage(QString code)
{
    if (locale==code || (code!="system" && !supportedLanguage(code))) return;
    locale = code;
    persist("ui/language",locale);
    translate();
}

void Controller::setRenderByDefault(bool enabled)
{
    if (renderMarkupFirst==enabled) return;
    renderMarkupFirst = enabled;
    persist("ui/renderByDefault",enabled);
    Q_EMIT renderByDefaultChanged();
}

void Controller::refreshCloseAction()
{
    // A different window may already have handled the first close.
    prefs.sync();
    const auto action = prefs.value("ui/closeAction").toString();
    if (action==closing || !closeActions.contains(action)) return;
    closing = action;
    Q_EMIT closeActionChanged();
}

void Controller::setCloseAction(const QString& action)
{
    if (closing==action || !closeActions.contains(action)) return;
    closing = action;
    persist("ui/closeAction",closing);
    Q_EMIT closeActionChanged();
}

void Controller::refreshAutoStart()
{
    if (!loginItems) return;
    loginItems->sync();
    const auto command = loginItems->value("RiwoDrop").toString();
    const bool enabled = command.compare(loginCommand(),Qt::CaseInsensitive)==0;
    if (startsAtLogin==enabled) return;
    startsAtLogin = enabled;
    Q_EMIT autoStartChanged();
}

void Controller::setAutoStart(bool enabled)
{
    // Another portable copy may now own the entry. Only remove our own command.
    refreshAutoStart();
    if (!loginItems || startsAtLogin==enabled) return;
    if (enabled) loginItems->setValue("RiwoDrop",loginCommand());
    else loginItems->remove("RiwoDrop");
    refreshAutoStart();
    if (startsAtLogin!=enabled || loginItems->status()!=QSettings::NoError)
        Q_EMIT notice(tr("无法更改开机自启设置"),true);
}

QVariantMap Controller::proxy() const
{
    return {{"mode",options.proxy},{"host",options.host},{"port",options.port}};
}

void Controller::setProxy(QString mode, QString host, int port)
{
    host = host.trimmed();
    if (mode!="system" && mode!="direct" && mode!="http" && mode!="socks5") return;
    static const QRegularExpression invalid(R"([\s/@?#])");
    if (port<1 || port>65535 || host.size()>253 || host.contains(invalid) ||
        ((mode=="http" || mode=="socks5") && host.isEmpty())) return;
    if (mode==options.proxy && host==options.host && port==options.port) return;
    options.proxy = mode;
    options.host = host;
    options.port = port;
    persist("network/proxy",proxy());
    catalog.setNetwork(options);
    merge();
    Q_EMIT networkChanged();
}

void Controller::setSpeedLimit(int value)
{
    if (value==limit || value<0 || value>10000000) return;
    limit = value;
    options.download->set(limit);
    outgoingLimit->set(limit);
    persist("network/limit",limit);
    Q_EMIT networkChanged();
}

void Controller::setHttps(bool enabled)
{
    if (secure==enabled) return;
    secure = enabled;
    persist("network/https",secure);
    options.encryptedOnly = secure;
    catalog.setNetwork(options);
    merge(CatalogChange::Offline);
    Q_EMIT networkChanged();
    restart();
}

void Controller::setHttp2(bool enabled)
{
    if (allowHttp2==enabled) return;
    allowHttp2 = enabled;
    persist("network/http2",allowHttp2);
    Q_EMIT networkChanged();
    restart();
}

QVariantMap Controller::session() const
{
    QStringList addresses, adapters;
    QString selectedIcon = "Network", statusIcon = "Network";
    const auto selected = selectedBindings();
    for (const auto& net : catalog.networks()) {
        const auto ip = net.address();
        const auto icon = net.type==nearby::InterfaceType::Cellular ? "Cellular" :
                          net.type==nearby::InterfaceType::Wifi ? "Wifi" :
                          net.type==nearby::InterfaceType::Ethernet ? "Ethernet" : "Network";
        if (net.id==selected.adapterId && ip==selected.web) selectedIcon = icon;
        if (addresses.contains(ip) || (state.running() && !state.lan.contains(ip))) continue;
        if (addresses.isEmpty()) statusIcon = icon;
        else if (statusIcon!=icon) statusIcon = "Network";
        addresses.append(ip);
        const auto name = net.name;
        adapters.append(name.isEmpty() ? ip : name+"  ·  "+ip);
    }
    const bool waiting = !restoreAddress.isEmpty();
    if (waiting) {
        addresses.clear();
        adapters.clear();
        statusIcon = "Network";
    }
    const QUrl endpoint(state.link);
    const auto address = waiting ? restoreAddress : state.running() ? state.address : selected.web;
    const bool online = !waiting && selected.web==state.address && !state.link.isEmpty();
    return {{"link",online ? state.link : QString{}},{"appCount",catalog.advertisedCount()},
            {"busy",shareBusy()},
            {"fingerprint",QString::fromLatin1(state.fingerprint)},{"running",state.running() || waiting},{"clients",state.clients},
            {"address",address},{"networkIcon",selectedIcon},{"adapterId",waiting ? restoreAdapter : selected.adapterId},
            {"statusIcon",statusIcon},{"addresses",addresses},{"adapters",adapters},
            {"protocol",endpoint.scheme().toUpper()},{"port",endpoint.port()},
            {"uploads",state.uploads},{"minutes",minutes},{"discoverable",catalog.advertisedCount()>0},
            {"preparing",state.preparing},{"receiving",state.receiving},
            {"confirmQuit",bool(state.receiving || state.preparing)}};
}

QString Controller::remaining() const
{
    if (!state.running()) return tr("未开始");
    if (state.expires==std::chrono::steady_clock::time_point::max()) return tr("不会自动到期");
    auto left = std::max<qint64>(0,std::chrono::ceil<std::chrono::seconds>(
        state.expires-std::chrono::steady_clock::now()).count());
    if (left>=86400) return tr("剩余 %1 天 %2 小时").arg(left/86400).arg(left/3600%24);
    const auto prefix = left>=3600 ? QString::number(left/3600)+":" : QString{};
    return tr("剩余 %1:%2").arg(prefix+QString::number(left/60%60).rightJustified(2,'0'))
                           .arg(left%60,2,10,QChar('0'));
}

QStringList Controller::history() const
{
    QStringList entries;
    for (const auto& event : log)
        entries.append(event.time+translatedEvent(event.message));
    return entries;
}

void Controller::addEvent(const QString& message)
{
    log.prepend({QTime::currentTime().toString("hh:mm:ss   "),message,QString::number(++lastEventId)});
    if (log.size()>200) log.removeLast();
    Q_EMIT historyChanged();
}

QVariantList Controller::events() const
{
    QVariantList entries;
    for (const auto& event : log)
        entries.append(QVariantMap{{"key",event.id},{"text",event.time+translatedEvent(event.message)}});
    return entries;
}

void Controller::update(State next,const QString& message,bool error)
{
    const bool changedLink = state.link!=next.link || state.address!=next.address ||
                             state.discoveryId!=next.discoveryId || state.adapterId!=next.adapterId;
    const bool changedLan = state.lan!=next.lan;
    const bool changedReaders = state.readers!=next.readers;
    const bool changedItems = state.items!=next.items;
    const bool changedLocal = state.localShares!=next.localShares;
    const bool changedSession = changedLink || changedLan || state.shareCommand!=next.shareCommand ||
        state.uploads!=next.uploads || state.clients!=next.clients || state.preparing!=next.preparing ||
        state.receiving!=next.receiving;
    // Expiry also stops sharing. Ignore old snapshots during a new start.
    if (state.running() && !next.running() && next.shareCommand==shareCommand) clearShareRestore();
    state = std::move(next);
    if (changedLink) {
        downloads.setReceiverTls(state.link.isEmpty() ? nullptr : state.receiverTls);
        Q_EMIT tick();
        if (!state.link.isEmpty()) {
            persist("share/port",QUrl(state.link).port());
            if (prefs.value("share/adapter")==state.adapterId && prefs.value("share/address")!=state.address)
                persist("share/address",state.address);
        }
    }
    if (changedLan || changedLink) catalog.advertise(state);
    if (changedItems && !changedLink) catalog.manifestChanged();
    if (changedLocal) {
        removing.removeIf([&](const QString& id) {
            return std::ranges::find(state.localShares,id,&LocalShare::id)==state.localShares.end();
        });
        saveShares();
    }
    if (changedReaders) Q_EMIT readersChanged();
    if (changedItems || changedLocal) refreshShares();
    if (changedItems || changedLink) merge();
    if (!shareBusy() && restartPending) {
        restartPending = false;
        restart();
    }
    if (changedSession) Q_EMIT sessionChanged();
    if (message.isEmpty()) return;
    addEvent(message);
    if (error || message.startsWith("链接已到期")) Q_EMIT notice(translatedEvent(message),error);
}

void Controller::start(const QString& address,const QString& adapterId)
{
    if (shareBusy()) return;
    catalog.refreshInterfaces();
    if (shareBusy()) return; // The refresh may have resumed a saved share.
    const auto requested = bindings(address,adapterId);
    if (requested.web.isEmpty() || requested.web!=address) {
        Q_EMIT networkRequested();
        return;
    }
    restoreAddress.clear();
    restoreAdapter.clear();
    if (state.running()) {
        if (!state.link.isEmpty() && state.address==requested.web && state.adapterId==requested.adapterId) return;
        ++shareCommand;
        prefs.setValue("share/adapter",requested.adapterId);
        persist("share/address",requested.web);
        relay.rebind(state.discoveryId,requested,shareCommand);
        Q_EMIT sessionChanged();
    } else {
        listen(address,requested.adapterId);
    }
}

Bindings Controller::selectedBindings() const
{
    if (!state.adapterId.isEmpty()) return bindings(state.address,state.adapterId);
    return bindings(prefs.value("share/lastAddress").toString(),prefs.value("share/lastAdapter").toString());
}

Bindings Controller::bindings(const QString& address,const QString& adapterId) const
{
    Bindings result{{},adapterId,{}};
    for (const auto& net : catalog.networks()) {
        const auto ip = net.address();
        if (!result.lan.contains(ip)) result.lan.append(ip);
        if (!adapterId.isEmpty() && net.id!=adapterId) continue;
        if (ip==address || (!adapterId.isEmpty() && result.web.isEmpty())) {
            result.web = ip;
            result.adapterId = net.id;
        }
    }
    result.lan.sort();
    return result;
}

bool Controller::listen(const QString& address,const QString& adapterId)
{
    const auto requested = bindings(address,adapterId);
    if (shareBusy() || requested.adapterId.isEmpty()) return false;
    ++shareCommand;
    // A saved web adapter can be offline while other LANs are ready for App clients.
    if (!requested.web.isEmpty()) {
        prefs.setValue("share/adapter",requested.adapterId);
        persist("share/address",requested.web);
    }
    relay.listen(requested,std::chrono::minutes(minutes),prefs.value("share/lanUploads",true).toBool(),
                 prefs.value("share/port").toUInt(),secure,allowHttp2,shareCommand);
    Q_EMIT sessionChanged();
    return true;
}

void Controller::restart()
{
    // Combine settings changed during startup/renewal and never revive a stopped share.
    if (shareBusy()) restartPending = true;
    else if (state.running()) listen(state.address,state.adapterId);
}

void Controller::clearShareRestore()
{
    // Keep the picker selection separate from the legacy auto-start keys.
    if (!prefs.contains("share/address")) return;
    prefs.setValue("share/lastAddress",prefs.value("share/address"));
    prefs.setValue("share/lastAdapter",prefs.value("share/adapter"));
    prefs.remove("share/adapter");
    prefs.remove("share/address");
    prefs.sync();
}

void Controller::stopSharing()
{
    restoreAddress.clear();
    restoreAdapter.clear();
    clearShareRestore();
    relay.stop(++shareCommand);
    Q_EMIT sessionChanged();
}

void Controller::setSharing(bool enabled)
{
    if (shareBusy() || enabled==(state.running() || !restoreAddress.isEmpty())) return;
    if (!enabled) {
        stopSharing();
    } else {
        const auto selected = selectedBindings();
        start(selected.web,selected.adapterId);
    }
}

void Controller::renew()
{
    if (shareBusy() || state.link.isEmpty()) return;
    if (listen(state.address,state.adapterId)) Q_EMIT notice(tr("已请求更新链接，原链接将失效"),false);
    else Q_EMIT networkRequested();
}

void Controller::setDuration(int value)
{
    if (value==minutes || value<0 || value>maxMinutes) return;
    minutes = value;
    persist("share/minutes",minutes);
    Q_EMIT sessionChanged();
    if (!state.running() && !shareBusy()) return;
    restart();
    Q_EMIT notice(tr("有效期已更改，请使用新链接"),false);
}

void Controller::allowUploads(bool enabled)
{
    if (!state.running()) return;
    if (prefs.value("share/lanUploads",true).toBool()!=enabled) persist("share/lanUploads",enabled);
    relay.allowUploads(enabled);
}

void Controller::addFiles(const QList<QUrl>& urls)
{
    QSet<QString> paths;
    for (const auto& url : urls) {
        if (!url.isLocalFile()) continue;
        const auto path = url.toLocalFile();
        const auto key = pathKey(path);
        if (key.isEmpty() || paths.contains(key)) continue;
        paths.insert(key);
        relay.share(path);
    }
    if (!paths.isEmpty()) Q_EMIT tabRequested(0);
}

void Controller::note(const QString& value)
{
    if (value.trimmed().isEmpty()) return;
    Q_EMIT tabRequested(0);
    relay.note(value,tr("便签"));
}

void Controller::saveEdit(FileEdit edit, const QUrl& destination)
{
    const auto id = edit.id;
    if (!destination.isEmpty() && !destination.isLocalFile()) {
        Q_EMIT editSaved(id,"failed",{});
        Q_EMIT notice(tr("保存失败，请检查文件和目标路径"),true);
        return;
    }
    const auto path = destination.toLocalFile();
    edit.destination = path;
    relay.saveEdit(std::move(edit),[this,id,path](EditResult result) {
        QMetaObject::invokeMethod(this,[this,id,path,result] {
            Q_EMIT editSaved(id,result.status,result.sha);
            if (result.status=="failed") Q_EMIT notice(tr("保存失败，请检查文件和目标路径"),true);
            if (result.status=="exported") Q_EMIT notice(tr("已另存到 %1").arg(path),false);
            if (result.status=="saved") Q_EMIT notice(tr("已保存"),false);
        },Qt::QueuedConnection);
    });
}

void Controller::saveNote(const QString& id, const QString& sha, const QString& text, const QUrl& destination)
{
    const auto path = destination.toLocalFile();
    const auto write = qMakePair(id,pathKey(path));
    if (pendingNoteWrites.contains(write)) return;
    pendingNoteWrites.insert(write);
    relay.saveNote(id,sha,text,path,[this,id,path,write](bool ok) {
        QMetaObject::invokeMethod(this,[this,id,path,write,ok] {
            pendingNoteWrites.remove(write);
            Q_EMIT noteSaved(id,ok,!path.isEmpty());
            if (!ok) Q_EMIT notice(tr("保存失败，请检查便签和目标路径"),true);
            else Q_EMIT notice(path.isEmpty() ? tr("便签已保存") : tr("已另存到 %1").arg(path),false);
        },Qt::QueuedConnection);
    });
}

void Controller::remove(const QString& id)
{
    // Persist the intent now, but remove the row only after the relay has
    // withdrawn it from the manifest and acknowledged the change.
    if (std::ranges::find(state.localShares,id,&LocalShare::id)!=state.localShares.end()) {
        removing.insert(id);
        saveShares();
    }
    relay.remove(id);
}

Remote Controller::previewSource(const QString& key, const QString& savedPath) const
{
    for (const auto& item : state.items) {
        if (item.id==key && !item.path.isEmpty() && !item.missing && !item.review) return Remote{item};
    }
    return downloads.previewSource(key,savedPath);
}

void Controller::show(const QString& id)
{
    for (const auto& item : state.items) {
        if (item.id==id && item.note.isEmpty() && !item.imageNote && !item.path.isEmpty() && !reveal(item.path))
            Q_EMIT notice(tr("无法打开文件位置"),true);
    }
}

void Controller::restoreShares()
{
    const auto paths = QJsonDocument::fromJson(prefs.value("share/files").toByteArray()).array();
    static const QRegularExpression valid("^[A-Za-z0-9_-]{24}$");
    QSet<QString> ids, keys;
    for (const auto& value : paths) {
        const auto file = value.toObject();
        const auto path = file["path"].toString();
        const auto id = file["id"].toString();
        const auto key = pathKey(path);
        if (!QDir::isAbsolutePath(path) || !valid.match(id).hasMatch() ||
            ids.contains(id) || keys.contains(key)) continue;
        ids.insert(id);
        keys.insert(key);
        state.localShares.append({id,path,file["approvedSha"].toString()});
        if (state.localShares.size()==maxFiles) break;
    }
    if (paths.size()!=state.localShares.size()) saveShares();
    if (state.localShares.isEmpty()) return;
    state.preparing = int(state.localShares.size());
    refreshShares();
    relay.restore(state.localShares);
}

QVariantMap Controller::readers() const
{
    QVariantMap map;
    for (auto it=state.readers.cbegin(); it!=state.readers.cend(); ++it)
        map.insert(it.key(),it.value().toVariantList());
    return map;
}

void Controller::refreshShares()
{
    QHash<QString,const Item*> ready;
    for (const auto& item : std::as_const(state.items))
        if (item.source.isEmpty()) ready.insert(item.id,&item);
    outgoing.clear();
    for (const auto& file : std::as_const(state.localShares)) {
        if (auto item = ready.value(file.id); item && !removing.contains(file.id)) {
            QUrl thumbnail;
            if (item->imageNote && !item->review && !item->missing) {
                thumbnail = QUrl::fromLocalFile(file.path);
                thumbnail.setFragment(item->sha); // Refresh the thumbnail after editing in place.
            }
            auto row = displayFile(*item);
            row.insert(QVariantMap{{"id",file.id},{"path",file.path},{"restoring",false},
                {"missing",item->missing},{"review",item->review},{"thumbnail",thumbnail}});
            outgoing.append(row);
        } else {
            auto name = QFileInfo(file.path).fileName();
            if (name.startsWith(file.id+"-")) name.remove(0,file.id.size()+1);
            outgoing.append(QVariantMap{{"id",file.id},{"name",name},{"path",file.path},{"restoring",true}});
        }
    }
    Q_EMIT filesChanged();
}

void Controller::saveShares()
{
    QJsonArray files;
    for (const auto& file : std::as_const(state.localShares))
        if (!removing.contains(file.id)) files.append(QJsonObject{{"id",file.id},{"path",file.path},{"approvedSha",file.approvedSha}});
    const auto bytes = QJsonDocument(files).toJson(QJsonDocument::Compact);
    if (bytes!=prefs.value("share/files").toByteArray()) persist("share/files",bytes);
}

QUrl Controller::suggestedPath(const QString& name) const
{
    return QUrl::fromLocalFile(QDir(downloads.defaultFolder().toLocalFile()).filePath(name));
}

void Controller::copy(const QString& value, bool link)
{
    QGuiApplication::clipboard()->setText(value);
    Q_EMIT notice(link ? tr("链接已复制") : tr("文本已复制"),false);
}

QVariantList Controller::addresses() const
{
    QVariantList list;
    for (const auto& net : catalog.networks())
        list.append(QVariantMap{{"ip",net.address()},{"name",net.name},
                                {"id",net.id}});
    return list;
}

void Controller::merge(CatalogChange change)
{
    QList<Remote> list;
    for (auto item : std::as_const(state.items)) {
        if (item.source.isEmpty() || state.link.isEmpty() || (secure && state.fingerprint.isEmpty())) continue;
        item.versioned = true;
        item.source = tr("网页")+" · "+item.source;
        list.append({item,QUrl(state.link),hostId,state.fingerprint,options});
    }
    QJsonArray external;
    for (const auto& remote : catalog.files()) {
        if (secure && (remote.base.scheme()!="https" || remote.fingerprint.isEmpty())) continue;
        list.append(remote);
        list.last().network = options;
        const auto& file = remote.file;
        // Derive the browser URL only from the verified UDP endpoint and file ID.
        auto row = manifestFile(file);
        row.insert("host",remote.host);
        row.insert("source",file.source);
        row.insert("versioned",file.versioned);
        row.insert("url",remote.base.toString()+"/get/"+file.id);
        external.append(row);
    }
    QJsonArray removed;
    const auto& withdrawals = catalog.removed();
    for (auto i=withdrawals.cbegin();i!=withdrawals.cend();++i)
        removed.append(QJsonObject{{"host",i.key().section('/',0,0)},{"id",i.key().section('/',1)},{"reason",i.value()}});
    downloads.setAvailable(std::move(list),change,withdrawals);
    relay.setExternal(std::move(external),std::move(removed));
}
} // namespace drop
