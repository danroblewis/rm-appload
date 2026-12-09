#pragma once

#include <QObject>
#include <QPoint>
#include <QPointF>
#include <QProcess>
#include <QProcessEnvironment>
#include <QString>
#include <QImage>
#include <QJsonDocument>
#include <QPainter>
#include <QJsonObject>
#include <QJsonValue>
#include <QQuickPaintedItem>

#include <map>
#include <memory>
#include <optional>

#include "common.h"

namespace qtfb {
    // The memory a client draws into, and the QImage that views it. Shared by the client's backend and the
    // FBController showing it; it is unmapped when the last of the two lets go.
    struct SharedFramebuffer {
        unsigned char *shm = nullptr;
        size_t size = 0;
        int key = -1;
        QImage image;

        SharedFramebuffer() = default;
        SharedFramebuffer(const SharedFramebuffer &) = delete;
        SharedFramebuffer &operator=(const SharedFramebuffer &) = delete;
        ~SharedFramebuffer();
    };
}

class FBController : public QQuickPaintedItem
{
    Q_PROPERTY(bool active READ active NOTIFY activeChanged)
    Q_PROPERTY(int framebufferID MEMBER framebufferID WRITE setFramebufferID)
    Q_PROPERTY(bool allowScaling MEMBER allowScaling)
    Q_PROPERTY(int refreshMode READ refreshMode NOTIFY refreshModeChanged)
    Q_PROPERTY(QSize framebufferSize READ framebufferSize NOTIFY framebufferSizeChanged)
    Q_PROPERTY(FillMode fillMode MEMBER fillMode)
    Q_PROPERTY(Rotation fbRotation MEMBER fbRotation WRITE setFbRotation NOTIFY fbRotationChanged)
    Q_PROPERTY(bool sendFlippedRotationToClient MEMBER sendFlippedRotationToClient)
    Q_OBJECT
public:
    explicit FBController(QQuickItem *parent = nullptr) : QQuickPaintedItem(parent) { setAcceptTouchEvents(true); setAcceptedMouseButtons((Qt::MouseButtons) 0xFFFFFFFF); setFocusPolicy(Qt::StrongFocus); }
    virtual ~FBController();

    enum FillMode
    {
        Stretch,
        PreserveAspectFit,
        PreserveAspectCrop,
        Pad,
        Sharp // Centered, one to one or at the largest whole multiple that fits. Shrunk only if it doesn't fit.
    };
    Q_ENUMS(FillMode)

    enum Rotation
    {
        Deg0 = 0,
        Deg90L = 1,
        Deg90R = 2,
        Deg180 = 3,
    };
    Q_ENUMS(Rotation)

    void setFramebufferID(int fbID);

    int refreshMode() const;
    QSize framebufferSize() const;
    void setRefreshMode(int refreshMode);

    bool active() const;

    void markedUpdate(const QRect &rect = QRect());
    void setActive(bool active); // NOT QML ACCESSIBLE!
    virtual void paint(QPainter *painter);
    // Can be called from any thread, as long as this object can't be destroyed meanwhile
    // (see globalBackendsListMutex). The swap itself always happens on the GUI thread.
    void associateSHM(std::shared_ptr<qtfb::SharedFramebuffer> framebuffer);
    std::vector<struct qtfb::DeviceStateChangedContents> buildInitialStatePackets();
    void setFbRotation(Rotation rotation);

    // With clamp, a point outside of the image gives the nearest point in it.
    std::optional<QPoint> convertPointToQTFBPixels(const QPointF &input, bool clamp = false);
    QRect convertQTFBRectToScreen(const QRect &input);
    QRect translateToCounteractRotation(const QRect &input);

    virtual void mousePressEvent(QMouseEvent *me) override;
    virtual void mouseMoveEvent(QMouseEvent *me) override;
    virtual void mouseReleaseEvent(QMouseEvent *me) override;
    virtual void touchEvent(QTouchEvent *me) override;
    virtual void touchUngrabEvent() override;

    virtual void keyPressEvent(QKeyEvent *ke) override;
    virtual void keyReleaseEvent(QKeyEvent *ke) override;

    Q_INVOKABLE void virtualKeyboardKeyDown(int key);
    Q_INVOKABLE void virtualKeyboardKeyUp(int key);

signals:
    void activeChanged();
    void dragDown();
    void requestFullRefresh();
    void refreshModeChanged();
    void framebufferSizeChanged();
    void fbRotationChanged();

private:
    int framebufferID = -1;
    int _refreshMode = DEFAULT_WAVEFORM_MODE;
    bool _active = false;
    Rotation fbRotation = Deg0;
    bool allowScaling = false;
    bool sendFlippedRotationToClient = false;
    FillMode fillMode = Stretch;

    bool penDown = false;
    bool checkingGestureDragDown = false;
    bool refreshedScreenAlready = false;

    // Only touched on the GUI thread (and in paint(), which runs while the GUI thread is blocked).
    std::shared_ptr<qtfb::SharedFramebuffer> framebuffer;
    const QImage *image() const { return framebuffer ? &framebuffer->image : nullptr; }
    std::map<int, QPoint> activeTouches; // Finger ID -> Last position sent to the app

    void mouseEvent(QMouseEvent *me, int inputType);
    void releaseAllTouches();
    qtfb::DeviceStateChangedContents formRotationChangePacket();
};
