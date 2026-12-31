#include "fluiditem.h"
#include "../src/config.h"
#include "../src/image.h"
#include <epoxy/gl.h>
#include <QElapsedTimer>
#include <QFileSystemWatcher>
#include <QMouseEvent>
#include <QOpenGLFramebufferObject>
#include <QQuickOpenGLUtils>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <algorithm>
#include <cmath>

// Lives on the render thread. synchronize() is the only place where it may look
// at the item (the GUI thread is blocked then).
class FluidRenderer : public QQuickFramebufferObject::Renderer {
public:
    ~FluidRenderer() override {
        fw_sim_free(m_sim);
        fw_picture_unref(m_picture);
        fw_engine_free(m_engine);
        fw_config_free(m_config);
    }

    QOpenGLFramebufferObject *createFramebufferObject(const QSize &size) override {
        m_size = size;
        m_reload = true;
        return new QOpenGLFramebufferObject(size);
    }

    void synchronize(QQuickFramebufferObject *o) override {
        auto *item = static_cast<FluidItem *>(o);
        m_item = item;
        const float h = std::max(1.0, item->height());
        const QPointF p(item->m_pointer.x() / h, 1 - item->m_pointer.y() / h);
        m_stir = item->m_over && m_hadPointer && p != m_to;
        m_from = m_to;
        m_to = p;
        m_hadPointer = item->m_over;
        m_clicked = item->m_clicks != m_clicks;
        m_clicks = item->m_clicks;
        if (m_revision != item->m_revision) {
            m_revision = item->m_revision;
            m_path = item->imagePath();
            m_preset = item->m_preset;
            m_reload = true;
        }
    }

    void render() override {
        const bool ok = !m_failed && prepare();
        if (ok) {
            const float rate = m_config->fps;
            const float dt = m_clock.isValid() ? std::clamp(m_clock.restart() / 1000.f, .5f / rate, .05f) : 1 / rate;
            if (!m_clock.isValid()) m_clock.start();
            const float path[1][6] = { { float(m_from.x()), float(m_from.y()), float(m_to.x()), float(m_to.y()) } };
            if (m_clicked) fw_sim_click(m_sim, path[0][2], path[0][3], m_look.click);
            fw_sim_step(m_sim, &m_look, path, m_stir ? 1 : 0, dt);
            fw_sim_draw(m_sim, &m_look, framebufferObject()->handle());
        }
        m_stir = m_clicked = false;
        QQuickOpenGLUtils::resetOpenGLState();
        glBindVertexArray(0);
        QMetaObject::invokeMethod(m_item, "rendered", Qt::QueuedConnection, Q_ARG(bool, ok),
                                  Q_ARG(bool, ok && fw_sim_moving(m_sim)), Q_ARG(int, ok ? m_config->fps : 1));
    }

private:
    bool prepare() {
        if (!m_engine) {
            char *error = nullptr;
            const char *gpu = reinterpret_cast<const char *>(glGetString(GL_RENDERER));
            if (gpu && strstr(gpu, "llvmpipe") && !qEnvironmentVariableIsSet("FLUIDWALL_SOFTWARE"))
                error = const_cast<char *>("no GPU acceleration");
            else
                m_engine = fw_engine_new(&error);
            if (!m_engine) {
                qWarning("fluidwall: %s", error);
                m_failed = true;
                return false;
            }
        }
        if (!m_reload) return m_sim;
        m_reload = false;
        fw_config_free(m_config);
        char *file = fw_config_path();
        m_config = fw_config_load(file);
        g_free(file);
        if (!m_preset.isEmpty()) fw_config_use_preset(m_config, m_preset.toUtf8().constData());
        m_look = m_preset.isEmpty() ? *fw_config_look(m_config, m_path.toUtf8().constData()) : m_config->look;
        FwPlacement place = {};
        place.canvas_w = m_size.width();
        place.canvas_h = m_size.height();
        if (!fw_fit_parse(m_config->fit, &place.fit) || place.fit == FW_SPAN) place.fit = FW_ZOOM;
        GLint max = 0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max);
        int w = 0, h = 0;
        GError *err = nullptr;
        GdkPixbuf *pb = fw_image_load(m_path.toUtf8().constData(), &place, max, &w, &h, &err);
        fw_sim_free(m_sim);
        m_sim = nullptr;
        if (!pb) {
            qWarning("fluidwall: cannot use wallpaper: %s", err->message);
            g_error_free(err);
            return false;
        }
        const float reach = fw_image_reach(m_path.toUtf8().constData(), pb);
        const int depth = fw_image_depth(m_path.toUtf8().constData(), &pb);
        fw_picture_unref(m_picture);
        m_picture = fw_picture_new(gdk_pixbuf_read_pixels(pb), gdk_pixbuf_get_width(pb), gdk_pixbuf_get_height(pb),
                                   gdk_pixbuf_get_rowstride(pb), gdk_pixbuf_get_n_channels(pb), w, h, depth, reach);
        g_object_unref(pb);
        m_sim = fw_sim_new(m_engine, m_size.width(), m_size.height(), m_config->detail);
        fw_sim_show(m_sim, m_picture, &place, 0);
        return true;
    }

    FluidItem *m_item = nullptr;
    FwEngine *m_engine = nullptr;
    FwPicture *m_picture = nullptr;
    FwSim *m_sim = nullptr;
    FwConfig *m_config = nullptr;
    FwLook m_look = {};
    QString m_path, m_preset;
    QSize m_size;
    QPointF m_from, m_to;
    QElapsedTimer m_clock;
    int m_clicks = 0, m_revision = 0;
    bool m_hadPointer = false, m_stir = false, m_clicked = false, m_reload = false, m_failed = false;
};

FluidItem::FluidItem(QQuickItem *parent) : QQuickFramebufferObject(parent) {
    setMirrorVertically(true);   // OpenGL's first row is the bottom one
    m_timer.setSingleShot(true);
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, &QQuickItem::update);

    // fluidwall-settings edits this file; saving replaces it, so watch the folder.
    char *file = fw_config_path();
    char *dir = g_path_get_dirname(file);
    g_mkdir_with_parents(dir, 0700);
    auto *watcher = new QFileSystemWatcher({ QString::fromUtf8(dir) }, this);
    if (g_file_test(file, G_FILE_TEST_EXISTS)) watcher->addPath(QString::fromUtf8(file));
    auto reread = [this] { m_revision++; Q_EMIT changed(); update(); };
    connect(watcher, &QFileSystemWatcher::directoryChanged, this, reread);
    connect(watcher, &QFileSystemWatcher::fileChanged, this, reread);
    g_free(dir);
    g_free(file);
}

QQuickFramebufferObject::Renderer *FluidItem::createRenderer() const {
    if (window()->rendererInterface()->graphicsApi() != QSGRendererInterface::OpenGL) {
        qWarning("fluidwall: Plasma is not drawing with OpenGL, showing a still picture");
        return nullptr;
    }
    return new FluidRenderer;
}

void FluidItem::setImage(const QString &v) { if (v != m_image) { m_image = v; m_revision++; Q_EMIT changed(); update(); } }
void FluidItem::setPreset(const QString &v) { if (v != m_preset) { m_preset = v; m_revision++; Q_EMIT changed(); update(); } }

QString FluidItem::imagePath() const {
    if (!m_image.isEmpty()) return m_image.startsWith(QLatin1String("file:")) ? QUrl(m_image).toLocalFile() : m_image;
    char *file = fw_config_path();
    FwConfig *c = fw_config_load(file);
    QString path = QString::fromUtf8(c->image);
    fw_config_free(c);
    g_free(file);
    return path == QLatin1String("auto") ? QStringLiteral(DATADIR "/default.jpg") : path;
}

void FluidItem::rendered(bool ok, bool moving, int fps) {
    if (ok != m_running) { m_running = ok; Q_EMIT runningChanged(); }
    if (moving && !m_timer.isActive()) m_timer.start(std::max(1, 1000 / fps - 2));   // vsync takes the rest
}

// The desktop's icons and menus sit above the wallpaper and take the mouse, so
// listen in on the window. Nothing is ever consumed.
void FluidItem::itemChange(ItemChange change, const ItemChangeData &data) {
    if (change == ItemSceneChange) {
        if (window()) window()->removeEventFilter(this);
        if (data.window) data.window->installEventFilter(this);
    }
    QQuickFramebufferObject::itemChange(change, data);
}

bool FluidItem::eventFilter(QObject *, QEvent *e) {
    if (e->type() == QEvent::MouseMove || e->type() == QEvent::MouseButtonPress) {
        touch(static_cast<QMouseEvent *>(e)->scenePosition(), e->type() == QEvent::MouseButtonPress);
    } else if (e->type() == QEvent::Leave) {
        m_over = false;
    }
    return false;
}

void FluidItem::touch(const QPointF &scene, bool click) {
    m_pointer = mapFromScene(scene);
    m_over = contains(m_pointer);
    if (click && m_over) m_clicks++;
    if (m_over && !m_timer.isActive()) update();
}
