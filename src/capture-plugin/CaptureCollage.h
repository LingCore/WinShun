#pragma once

#include "Collage.h"

#include <QAbstractListModel>
#include <QImage>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QtQml/qqmlregistration.h>

#include <vector>

namespace ws::captureplugin {

// 拼图 (GitHub #802), what CollagePanel.qml shows: the pictures sent there
// (Alt+D in a capture, the editing window or on a pin, the 晾衣绳's menu,
// pasted or dropped in), in their order, a small picture of each for the
// list; how they are laid out (capture::collage::Layout, kept for next
// time by its owner); the whole as it will come out, smaller; and what is
// done with it. Making the whole and the outputs are its owner's (CaptureApp):
// this says what was asked.
class CaptureCollage : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Provided by the application")
    Q_PROPERTY(int count READ count NOTIFY countChanged FINAL)
    Q_PROPERTY(int direction READ direction WRITE setDirection NOTIFY optionsChanged FINAL) // Direction
    Q_PROPERTY(int align READ align WRITE setAlign NOTIFY optionsChanged FINAL) // Align
    Q_PROPERTY(int gap READ gap WRITE setGap NOTIFY optionsChanged FINAL)
    Q_PROPERTY(int margin READ margin WRITE setMargin NOTIFY optionsChanged FINAL)
    Q_PROPERTY(int background READ background WRITE setBackground NOTIFY optionsChanged FINAL) // Background
    Q_PROPERTY(int maxSpace READ maxSpace CONSTANT FINAL)
    // The backgrounds to choose from, in Background's order: {value, fill, mark}, fill the
    // picture's own colour (transparent for none), mark a tick that shows on it.
    Q_PROPERTY(QVariantList backgrounds READ backgrounds CONSTANT FINAL)
    Q_PROPERTY(QImage preview READ preview NOTIFY previewChanged FINAL)
    // The whole's size, "1920 × 3240" (its pixels); empty with no pictures.
    Q_PROPERTY(QString sizeText READ sizeText NOTIFY previewChanged FINAL)
    // Longer than a picture may be (collage::kMaxSide): nothing can be made of it.
    Q_PROPERTY(bool tooLarge READ tooLarge NOTIFY previewChanged FINAL)
    // The capture's 加入拼图 key ("Alt+D"; empty: none), for what the empty window says.
    Q_PROPERTY(QString keyText READ keyText NOTIFY keysChanged FINAL)
    // A save folder was chosen: Ctrl+S is 保存, else 另存为… (#194, as in the capture).
    Q_PROPERTY(bool saveDirect READ saveDirect NOTIFY keysChanged FINAL)

public:
    enum Direction { Down, Across };
    Q_ENUM(Direction)
    enum Align { Start, Middle, End };
    Q_ENUM(Align)
    enum Background { White, Grey, Black, Clear };
    Q_ENUM(Background)
    enum Role { ThumbnailRole = Qt::UserRole + 1, SizeRole };

    explicit CaptureCollage(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return int(m_pictures.size()); }
    int direction() const { return int(m_layout.direction); }
    void setDirection(int direction);
    int align() const { return int(m_layout.align); }
    void setAlign(int align);
    int gap() const { return m_layout.gap; }
    void setGap(int gap);
    int margin() const { return m_layout.margin; }
    void setMargin(int margin);
    int background() const { return int(m_layout.background); }
    void setBackground(int background);
    static int maxSpace() { return capture::collage::kMaxSpace; }
    static QVariantList backgrounds();
    const capture::collage::Layout& layout() const { return m_layout; }
    void setLayout(const capture::collage::Layout& layout); // what was kept, without optionsEdited
    QImage preview() const { return m_preview; }
    QString sizeText() const;
    bool tooLarge() const { return !m_pictures.empty() && m_size.isEmpty(); }
    QString keyText() const { return m_keyText; }
    bool saveDirect() const { return m_saveDirect; }
    void setKeys(const QString& keyText, bool saveDirect)
    {
        if (keyText == m_keyText && saveDirect == m_saveDirect)
            return;
        m_keyText = keyText;
        m_saveDirect = saveDirect;
        emit keysChanged();
    }

    // At the end of the list.
    void add(const QImage& picture);
    // The whole at its own size; null with no pictures or too large (said then).
    QImage composed();
    void say(const QString& text, bool failed = false) { emit noticed(text, failed); }

    Q_INVOKABLE void move(int from, int to);
    Q_INVOKABLE void remove(int index);
    Q_INVOKABLE void clear();
    Q_INVOKABLE void paste() { emit pasteRequested(); } // Ctrl+V: a picture or picture files on the clipboard
    Q_INVOKABLE void drop(const QList<QUrl>& urls); // picture files dropped on the window
    Q_INVOKABLE void copy();
    Q_INVOKABLE void save(bool ask); // ask: 另存为…
    Q_INVOKABLE void pin();
    Q_INVOKABLE void edit();
    Q_INVOKABLE void close() { emit closeRequested(); }

signals:
    void countChanged();
    void optionsChanged();
    void optionsEdited(); // by the user: to keep
    void previewChanged();
    void keysChanged();
    void noticed(const QString& text, bool failed);
    void copyRequested(const QImage& whole);
    void saveRequested(const QImage& whole, bool ask); // ask: 另存为…
    void pinRequested(const QImage& whole);
    void editRequested(const QImage& whole);
    void pasteRequested();
    void filesDropped(const QStringList& files);
    void closeRequested();

private:
    struct Picture {
        QImage image;
        QImage thumbnail;
    };
    void edited(); // an option changed by the user
    void changed(); // the pictures or the options: the preview again, soon
    void render();

    std::vector<Picture> m_pictures;
    capture::collage::Layout m_layout;
    QImage m_preview;
    QSize m_size; // the whole's, empty: none or too large
    QTimer m_renderLater;
    QString m_keyText;
    bool m_saveDirect = false;
};

} // namespace ws::captureplugin
