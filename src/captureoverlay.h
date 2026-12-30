#pragma once
#include <QImage>
#include <QQuickView>
#include <QQuickPaintedItem>

namespace drop {
class Screenshot;
class CaptureCanvas;
struct Theme;

// All pointer and annotation positions are screen-local logical coordinates.
// Only the final crop and pixel sampling use the native display resolution.
class CaptureOverlay final : public QQuickView {
    Q_OBJECT
    Q_PROPERTY(QVariantMap tools READ toolState NOTIFY toolsChanged)
    Q_PROPERTY(bool editing READ isEditing CONSTANT)
    Q_PROPERTY(QStringList swatches READ swatches CONSTANT)
    Q_PROPERTY(QStringList faces READ faces CONSTANT)
    friend class CaptureCanvas;
public:
    CaptureOverlay(Screenshot& owner, QScreen* screen, QImage frame, bool editing = false);

    QVariantMap toolState() const;
    bool isEditing() const { return editing; }
    QStringList swatches() const;
    QStringList faces() const;
    Q_INVOKABLE void trigger(const QString& action);
    Q_INVOKABLE void setOption(const QString& key, int value);
    Q_INVOKABLE void resizeEditor();
    Q_INVOKABLE void commitText(bool cancel = false);
    Q_INVOKABLE void copyRecognition();
    Q_INVOKABLE bool saveImage(const QUrl& url);
Q_SIGNALS:
    void toolsChanged();
    void recognitionStarted(QRect area);
    void recognitionFinished(QString text, bool success);
    void saveRequested(QUrl suggestedFile);

private:
    enum Tool { None, Box, Oval, Arrow, Pen, Mosaic, Text, Emoji };
    enum Drag { Idle, Select, Move, Resize, Draw, MoveLabel };
    struct Mark {
        Tool tool = None;
        int color = 0, weight = 1, outline = 0;
        QPolygonF points;
        QString text;
        int wrapWidth = 0;
        int fontSize = 24;
        bool operator==(const Mark&) const = default;
        QFont font() const;
        QPen textStroke() const;
        QRectF measureText(int width, int* editorMargin = nullptr);
        void fitText(const QRect& crop);
        QRectF labelBounds(QPainter* painter = nullptr) const;
        void paint(QPainter& p, const QRect& crop, const QImage& mosaic) const;
    };
    struct Change {
        int index;
        Mark before, after;
    };

    QRect rect() const { return {QPoint(),size()}; }
    void paint(QPainter& painter);
    void press(QMouseEvent*);
    void release(QMouseEvent*);
    void doubleClick(QMouseEvent*);
    void key(QKeyEvent*);
    void closeEvent(QCloseEvent*) override;
    void redraw();
    QRect pixels() const;
    QRect windowAt(QPoint pos) const;
    Qt::Edges edgesAt(QPoint pos) const;
    int labelAt(QPoint pos) const;
    void reset();
    void dragTo(QPoint pos, Qt::KeyboardModifiers mods);
    void choose(Tool next);
    void optionsChanged();
    void selectLabel(int index);
    void applyStyle();
    void beginText(QPoint pos);
    void record(int index, const Mark& mark);
    void apply(const Change& change, bool forward);
    void history(bool redo);
    void refresh();
    void complete();
    void share();
    void save();
    void pin();
    void extract();

    Screenshot& owner;
    const Theme& theme;
    const bool editing;
    QImage frame, result, mosaic;
    QList<QRect> windows;
    QRect selection, initial;
    QPoint start, pointer;
    Qt::Edges edges;
    Drag drag = Idle;
    Tool tool = None;
    int color = 0, weight = 1, outline = 0, emoji = 0, fontSize = 24, selected = -1;
    QList<Mark> marks;
    QList<Change> changes, undone;
    Mark draft{};
    CaptureCanvas* canvas;
    QQuickItem *bar = nullptr, *editor = nullptr;
    QQuickPaintedItem* strokeLayer;
    QString recognized;
    int recognitionJob = 0;
};
} // namespace drop
