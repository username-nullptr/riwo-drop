#pragma once
#include <QAbstractNativeEventFilter>
#include <QKeySequence>
#include <QObject>
#include <QImage>
#include <QVariantMap>

namespace drop {
class CaptureOverlay;
struct Theme;

class Screenshot final : public QObject, private QAbstractNativeEventFilter {
    Q_OBJECT
    Q_PROPERTY(QString shortcut READ shortcut NOTIFY shortcutChanged)
    Q_PROPERTY(bool available READ available NOTIFY shortcutChanged)
    Q_PROPERTY(bool global READ global CONSTANT)
public:
    explicit Screenshot(const QString& saved, QVariantMap tools = {}, QObject* parent = nullptr);
    ~Screenshot() override;
    QString shortcut() const { return sequence.toString(QKeySequence::PortableText); }
    bool available() const { return registered; }
    bool global() const;
    void setTheme(const QString& name);
    Q_INVOKABLE QString assign(int key, int modifiers);
    Q_INVOKABLE QString reset();
    Q_INVOKABLE void capture();
    void annotate(const QImage& image);

Q_SIGNALS:
    void shortcutChanged();
    void toolsChanged(const QVariantMap& tools);
    void activated();
    void copied();
    void shareRequested(const QImage& image);
    void textShareRequested(const QString& text);
    void annotated(const QImage& image);
    void failed();

private:
    friend class CaptureOverlay;
    void remember(const QString& key, const QVariant& value);
    void finish();
    bool nativeEventFilter(const QByteArray&, void*, qintptr*) override;
    bool bind(QKeyCombination combination);
    QKeySequence sequence;
    const Theme* theme;
    QVariantMap tools;
    bool registered = false;
    int hotkeyId = 0;
    QList<CaptureOverlay*> overlays;
};
} // namespace drop
