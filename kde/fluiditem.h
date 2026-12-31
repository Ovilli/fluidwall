// The fluid as a Qt Quick item, for the Plasma wallpaper in package/.
#pragma once
#include <QQuickFramebufferObject>
#include <QTimer>
#include <QUrl>
#include <QtQml/qqmlregistration.h>

class FluidItem : public QQuickFramebufferObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QString image MEMBER m_image WRITE setImage NOTIFY changed)
    Q_PROPERTY(QString preset MEMBER m_preset WRITE setPreset NOTIFY changed)
    Q_PROPERTY(QUrl imageUrl READ imageUrl NOTIFY changed)
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)
public:
    explicit FluidItem(QQuickItem *parent = nullptr);
    Renderer *createRenderer() const override;
    void setImage(const QString &v);
    void setPreset(const QString &v);
    QUrl imageUrl() const { return QUrl::fromLocalFile(imagePath()); }
    QString imagePath() const;
    bool running() const { return m_running; }
Q_SIGNALS:
    void changed();
    void runningChanged();
protected:
    bool eventFilter(QObject *o, QEvent *e) override;
    void itemChange(ItemChange change, const ItemChangeData &data) override;
private:
    friend class FluidRenderer;
    Q_INVOKABLE void rendered(bool ok, bool moving, int fps);   // from the render thread
    void touch(const QPointF &scene, bool click);
    QString m_image, m_preset;
    QPointF m_pointer;
    bool m_over = false, m_running = false;
    int m_clicks = 0, m_revision = 1;
    QTimer m_timer;
};
