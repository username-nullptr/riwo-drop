#pragma once
#include "network/nearbycatalog.h"
#include "downloads/downloads.h"
#include "share/relay.h"
#include "updates/updates.h"
#include <QColor>
#include <QFont>
#include <QSet>
#include <QSettings>
#include <QTimer>
#include <QTranslator>
#include <QVariantMap>

class QQmlApplicationEngine;

namespace drop {
class Controller final : public QObject {
    Q_OBJECT
    Q_PROPERTY(int speedLimit READ speedLimit WRITE setSpeedLimit NOTIFY networkChanged)
    Q_PROPERTY(bool https READ https WRITE setHttps NOTIFY networkChanged)
    Q_PROPERTY(bool http2 READ http2 WRITE setHttp2 NOTIFY networkChanged)
    Q_PROPERTY(QVariantMap proxy READ proxy NOTIFY networkChanged)
    Q_PROPERTY(QString theme READ theme WRITE setTheme NOTIFY themeChanged)
    Q_PROPERTY(QVariantMap palettes READ palettes CONSTANT)
    Q_PROPERTY(QString language READ language WRITE setLanguage NOTIFY languageChanged)
    Q_PROPERTY(QString effectiveLanguage READ effectiveLanguage NOTIFY languageChanged)
    Q_PROPERTY(QVariantList languageOptions READ languageOptions NOTIFY systemLanguageChanged)
    Q_PROPERTY(QString closeAction READ closeAction WRITE setCloseAction NOTIFY closeActionChanged)
    Q_PROPERTY(bool autoStartAvailable READ autoStartAvailable CONSTANT)
    Q_PROPERTY(bool autoStart READ autoStart WRITE setAutoStart NOTIFY autoStartChanged)
    Q_PROPERTY(bool renderByDefault READ renderByDefault WRITE setRenderByDefault NOTIFY renderByDefaultChanged)
    Q_PROPERTY(bool touchInput READ usingTouch NOTIFY touchInputChanged)
    Q_PROPERTY(bool saved READ saved NOTIFY savedChanged)
    Q_PROPERTY(QVariantMap session READ session NOTIFY sessionChanged)
    Q_PROPERTY(QVariantList addressOptions READ addresses NOTIFY addressesChanged)
    Q_PROPERTY(QVariantList shared READ shared NOTIFY filesChanged)
    Q_PROPERTY(QVariantMap readers READ readers NOTIFY readersChanged)
    Q_PROPERTY(QStringList history READ history NOTIFY historyChanged)
    Q_PROPERTY(QVariantList events READ events NOTIFY historyChanged)
    Q_PROPERTY(QString remaining READ remaining NOTIFY tick)
    Q_PROPERTY(QVariantMap versions READ versions CONSTANT)
    Q_PROPERTY(QString localName READ localName CONSTANT)
public:
    explicit Controller(nearby::Config network = {}, QSettings* loginItems = nullptr);
    static void loadStartup(QQmlApplicationEngine&);
    void load(QQmlApplicationEngine&);
    void startUpdates();
    Q_INVOKABLE void installUpdate(bool restart = true) { installUpdate(updates,restart); }
    void installUpdate(Updates& installer, bool restart);
    Remote previewSource(const QString& key, const QString& savedPath) const;
    Downloads downloads;
    int speedLimit() const { return limit; }
    bool https() const { return secure; }
    bool http2() const { return allowHttp2; }
    QVariantMap proxy() const;
    void setSpeedLimit(int value);
    void setHttps(bool enabled);
    void setHttp2(bool enabled);
    Q_INVOKABLE void setProxy(QString mode, QString host, int port);
    QString theme() const { return themeName; }
    QVariantMap palettes() const;
    QString language() const { return locale; }
    QString effectiveLanguage() const { return locale=="system" ? systemLanguage : locale; }
    QVariantList languageOptions() const;
    static QString matchLanguage(const QStringList& preferences);
    QString closeAction() const { return closing; }
    bool autoStartAvailable() const { return loginItems!=nullptr; }
    bool autoStart() const { return startsAtLogin; }
    bool renderByDefault() const { return renderMarkupFirst; }
    void setRenderByDefault(bool enabled);
    bool usingTouch() const { return touchInput; }
    bool saved() const { return prefs.status()==QSettings::NoError; }
    void setTheme(const QString&);
    void setLanguage(QString);
    void setCloseAction(const QString&);
    Q_INVOKABLE void refreshCloseAction();
    void setAutoStart(bool enabled);
    Q_INVOKABLE void refreshAutoStart();
    QVariantMap session() const;
    QVariantList shared() const { return outgoing; }
    QVariantMap readers() const;
    QStringList history() const;
    QVariantList events() const;
    QString remaining() const;
    QString localName() const { return nearby::localName(); }

    QVariantMap versions() const;
    Q_INVOKABLE QString renderMarkup(const QString& source, const QString& type, const QFont& font,
                                     const QColor& linkColor = QColor()) const;
    Q_INVOKABLE QString licenseText(const QString& name) const;
    QVariantList addresses() const;
    Q_INVOKABLE void refreshInterfaces() { catalog.refreshInterfaces(); }
    Q_INVOKABLE void start(const QString& address, const QString& adapterId = {});
    void power() { setSharing(!state.running() && restoreAddress.isEmpty()); }
    Q_INVOKABLE void setSharing(bool enabled);
    Q_INVOKABLE void renew();
    Q_INVOKABLE void setDuration(int value);
    Q_INVOKABLE void allowUploads(bool enabled);
    Q_INVOKABLE void addFiles(const QList<QUrl>& urls);
    Q_INVOKABLE void note(const QString& value);
    void saveEdit(FileEdit edit, const QUrl& destination);
    Q_INVOKABLE void saveNote(const QString& id, const QString& sha, const QString& text, const QUrl& destination = {});
    Q_INVOKABLE void remove(const QString& id);
    Q_INVOKABLE void approve(const QString& id, const QString& sha) { relay.approve(id,sha); }
    Q_INVOKABLE void show(const QString& id);
    Q_INVOKABLE QUrl suggestedPath(const QString& name) const;
    Q_INVOKABLE void copy(const QString& value, bool link = false);

Q_SIGNALS:
    void networkChanged();
    void themeChanged();
    void languageChanged();
    void systemLanguageChanged();
    void closeActionChanged();
    void autoStartChanged();
    void renderByDefaultChanged();
    void touchInputChanged();
    void savedChanged();
    void sessionChanged();
    void addressesChanged();
    void filesChanged();
    void readersChanged();
    void historyChanged();
    void tick();
    void notice(QString text, bool error);
    void installFailed(QString reason, QString detail);
    void updateAvailable(QString message);
    void editSaved(QString id, QString status, QString sha);
    void noteSaved(QString id, bool ok, bool exported);
    void tabRequested(int index);
    void networkRequested();

private:
    bool eventFilter(QObject*, QEvent*) override;
    void translate();
    void persist(const QString& key, const QVariant& value);
    bool shareBusy() const { return state.shareCommand!=shareCommand; }
    bool listen(const QString& address,const QString& adapterId);
    void restart();
    void stopSharing();
    void clearShareRestore();
    Bindings selectedBindings() const;
    Bindings bindings(const QString& address,const QString& adapterId) const;
    void merge(CatalogChange change = CatalogChange::Manifest);
    void restoreShares();
    void refreshShares();
    void saveShares();
    void update(State next, const QString& message, bool error);

    QSettings prefs{QSettings::IniFormat,QSettings::UserScope,"Riwo","RiwoDrop"};
    QSettings* const loginItems;
    bool startsAtLogin = false;
    bool renderMarkupFirst = true;
    bool touchInput = false;
    QTranslator qtStrings, appStrings;
    QString locale, systemLanguage, closing, themeName;
    int minutes = 30;
    NetworkOptions options;
    Updates updates{prefs,options};
    std::shared_ptr<Bandwidth> outgoingLimit = std::make_shared<Bandwidth>();
    int limit = 0;
    bool secure = false;
    bool allowHttp2 = true;
    QString restoreAddress, restoreAdapter;
    quint64 shareCommand = 0;
    bool restartPending = false;
    State state;
    QVariantList outgoing;
    QSet<QPair<QString,QString>> pendingNoteWrites;
    QString hostId;
    QSet<QString> removing;
    struct Event { QString time, message, id; };
    QList<Event> log;
    quint64 lastEventId = 0;
    void addEvent(const QString& message);
    NearbyCatalog catalog;
    QTimer clock;
    Relay relay;
};
} // namespace drop
