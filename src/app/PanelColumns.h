#pragma once

#include <QObject>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

namespace ws {

class PanelColumns : public QObject {
    Q_OBJECT
    QML_ANONYMOUS
    Q_PROPERTY(QVariantList visibleColumns READ visibleColumns NOTIFY changed FINAL)
    Q_PROPERTY(QVariantList availableColumns READ availableColumns NOTIFY changed FINAL)
    // The 内容 list is showing (Panel.qml): its own columns (匹配内容) are listed and drawn. The
    // others' lists never have them, wherever they stand in the saved order.
    Q_PROPERTY(bool contentScope READ contentScope WRITE setContentScope NOTIFY changed FINAL)

public:
    explicit PanelColumns(QObject* parent = nullptr);
    void load(const QString& settingsFile);
    QVariantList visibleColumns() const;
    QVariantList availableColumns() const;
    bool contentScope() const noexcept { return m_content; }
    void setContentScope(bool content);
    Q_INVOKABLE void toggle(const QString& id);
    // `from` and `to` count the columns visibleColumns() lists.
    Q_INVOKABLE void move(int from, int to);
    Q_INVOKABLE void resize(const QString& id, int width);
    Q_INVOKABLE void reset();
    void retranslate() { emit changed(); }

signals:
    void changed();

private:
    struct Column {
        QString id;
        int width;
    };
    QList<Column> m_columns;
    QString m_settingsFile;
    bool m_content = false;
    QList<qsizetype> shown() const; // the places in m_columns of the columns this list has
    void save();
};

} // namespace ws
