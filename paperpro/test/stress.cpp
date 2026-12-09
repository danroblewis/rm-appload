// Off-tablet tests of the qtfb server and FBController: real sockets and shared memory, an offscreen window.
//   stress race N      N clients connect, draw, ask for refreshes and vanish while touches stream in
//   stress latency     how long a client waits behind refresh-mode messages
//   stress scale DIR   draws an rM2-sized image in each fill mode, checks the touch mapping, saves PNGs in DIR
#include <QtTest/QTest>
#include <QGuiApplication>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickView>
#include <QPointingDevice>
#include <QElapsedTimer>
#include <QPainter>
#include <QTemporaryFile>
#include <atomic>
#include <cstdio>
#include "qtfb/FBController.h"
#include "qtfb/fbmanagement.h"

static int connectClient(int key, int type, unsigned char **shm, size_t *size) {
    int fd = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    sockaddr_un addr{}; addr.sun_family = AF_UNIX; strcpy(addr.sun_path, SOCKET_PATH);
    if(::connect(fd, (sockaddr *) &addr, sizeof(addr))) { ::close(fd); return -1; }
    qtfb::ClientMessage m{}; m.type = MESSAGE_INITIALIZE; m.init.framebufferKey = key; m.init.framebufferType = type;
    send(fd, &m, sizeof(m), 0);
    qtfb::ServerMessage r{};
    do { if(recv(fd, &r, sizeof(r), 0) < 1) { ::close(fd); return -1; } } while(r.type != MESSAGE_INITIALIZE);
    FORMAT_SHM(name, r.init.shmKeyDefined);
    int s = shm_open(name, O_RDWR, 0);
    *size = r.init.shmSize;
    *shm = (unsigned char *) mmap(nullptr, *size, PROT_READ | PROT_WRITE, MAP_SHARED, s, 0);
    ::close(s);
    return *shm == MAP_FAILED ? -1 : fd;
}
static void simple(int fd, int type, int mode = 0) {
    qtfb::ClientMessage m{}; m.type = type; if(type == MESSAGE_SET_REFRESH_MODE) m.refreshMode = mode;
    send(fd, &m, sizeof(m), MSG_NOSIGNAL);
}
static FBController *makeController(QQuickView &view, int key, const char *fill) {
    QQmlComponent c(view.engine());
    c.setData(QByteArray("import QtQuick\nimport net.asivery.Framebuffer 1.0\nFBController { allowScaling: true; fillMode: FBController.") + fill +
              "; framebufferID: " + QByteArray::number(key) + " }", QUrl());
    auto *item = qobject_cast<FBController *>(c.create());
    if(!item) { qWarning() << c.errors(); exit(2); }
    item->setParentItem(view.contentItem());
    item->setSize(QSizeF(view.size()));
    return item;
}
static int shmCount() { return QDir("/dev/shm").entryList({"qtfb_*"}, QDir::Files | QDir::System).size(); }
static int fdCount() { return QDir("/proc/self/fd").entryList(QDir::NoDotAndDotDot | QDir::AllEntries | QDir::System).size(); }

int main(int argc, char **argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen"); qputenv("QT_QUICK_BACKEND", "software");
    QGuiApplication app(argc, argv);
    qInstallMessageHandler([](QtMsgType t, const QMessageLogContext &, const QString &s) { if(t != QtDebugMsg) fprintf(stderr, "%s\n", qPrintable(s)); });
    qmlRegisterType<FBController>("net.asivery.Framebuffer", 1, 0, "FBController");
    qtfb::management::start();
    QTest::qWait(200);
    QString mode = argc > 1 ? argv[1] : "race";
    QQuickView view; view.resize(1620, 2160); view.show();
    auto *touch = QTest::createTouchDevice();

    if(mode == "race") {
        int n = argc > 2 ? atoi(argv[2]) : 200, fds = 0;
        long touches = 0;
        for(int i = 0; i < n; i++) {
            int key = 1000 + i;
            auto *item = makeController(view, key, "PreserveAspectFit");
            std::atomic<bool> done{false};
            std::thread client([&, i] {
                unsigned char *shm; size_t size;
                int fd = connectClient(key, i % 2 ? FBFMT_RM2FB : FBFMT_RMPP_RGB565, &shm, &size);
                if(fd >= 0) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
                    memset(shm, i, size);
                    simple(fd, MESSAGE_UPDATE);
                    if(i % 5 == 0) simple(fd, MESSAGE_SET_REFRESH_MODE, 1);
                    std::this_thread::sleep_for(std::chrono::microseconds((i * 37) % 3000));
                    if(i % 3 == 0) simple(fd, MESSAGE_TERMINATE);
                    munmap(shm, size); ::close(fd);
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(i % 5 == 0 ? 20 : 10));
                done = true;
            });
            int y = 300;
            QTest::touchEvent(&view, touch).press(0, QPoint(800, y));
            while(!done) { // No sleep: a finger on the screen while the client goes away.
                y = y > 1800 ? 300 : y + 7;
                QTest::touchEvent(&view, touch).move(0, QPoint(800, y));
                touches++;
                QCoreApplication::processEvents();
            }
            QTest::touchEvent(&view, touch).release(0, QPoint(800, y));
            client.join();
            if(i % 7 == 0) { delete item; } else { item->deleteLater(); }
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            if(i == 20) fds = fdCount();
        }
        QTest::qWait(1500);
        printf("race: %d clients, %ld touches, no crash; shm left %d, fds %d -> %d\n", n, touches, shmCount(), fds, fdCount());
        return shmCount() != 0 || fdCount() > fds + 3;
    }
    if(mode == "latency") {
        auto *item = makeController(view, 77, "PreserveAspectFit");
        std::atomic<bool> done{false}; qint64 ms = 0;
        QObject::connect(item, &FBController::requestFullRefresh, [&] { if(item->refreshMode() == 1) done = true; });
        unsigned char *shm; size_t size; QElapsedTimer t;
        int fd = connectClient(77, FBFMT_RMPP_RGB565, &shm, &size);
        t.start();
        for(int k = 0; k < 5; k++) simple(fd, MESSAGE_SET_REFRESH_MODE, k % 2 ? 4 : 1);
        simple(fd, MESSAGE_REQUEST_FULL_REFRESH);
        while(!done && t.elapsed() < 20000) QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        ms = t.elapsed();
        printf("latency: 5 refresh-mode messages and a refresh request took %lld ms\n", (long long) ms);
        return !done;
    }
    // scale
    QString dir = argc > 2 ? argv[2] : ".";
    int bad = 0, key = 500;
    for(const char *fill : {"PreserveAspectFit", "Sharp"}) {
        auto *item = makeController(view, ++key, fill);
        unsigned char *shm; size_t size;
        int fd = connectClient(key, FBFMT_RM2FB, &shm, &size);
        QImage img(shm, RM2_WIDTH, RM2_HEIGHT, RM2_WIDTH * 2, QImage::Format_RGB16);
        { QPainter p(&img); p.setPen(Qt::black); p.drawRect(0, 0, RM2_WIDTH - 1, RM2_HEIGHT - 1);
          QFont f; f.setPixelSize(24); p.setFont(f);
          for(int l = 0; l < 60; l++) p.drawText(20, 60 + l * 30, "The quick brown fox jumps over the lazy dog, 0123456789. In rM2 pixels, line " + QString::number(l));
          for(int x = 1000; x < 1300; x += 2) p.drawLine(x, 100, x, 400); }
        simple(fd, MESSAGE_UPDATE);
        QTest::qWait(400);
        QImage shot = view.grabWindow();
        shot.save(dir + "/scale-" + fill + ".png");
        bool sharp = !strcmp(fill, "Sharp");
        if(sharp && shot.copy(108, 144, RM2_WIDTH, RM2_HEIGHT).convertToFormat(QImage::Format_RGB16) != img) { puts("FAIL: Sharp isn't one to one"); bad++; }
        // press inside the image, drag out of it, release outside
        auto expect = [&](QPoint at) { return sharp ? QPoint(std::clamp(at.x() - 108, 0, 1403), std::clamp(at.y() - 144, 0, 1871))
                                                    : QPoint(at.x() * 1404 / 1620, at.y() * 1872 / 2160); };
        auto check = [&](int type, QPoint at) {
            QTest::qWait(50); // Qt Quick holds touch moves back until the next frame.
            qtfb::ServerMessage r{};
            do { if(recv(fd, &r, sizeof(r), 0) < 1) { printf("FAIL %s: no message %x\n", fill, type); bad++; return; } } while(r.type != MESSAGE_USERINPUT);
            QPoint got(r.userInput.x, r.userInput.y), d = got - expect(at);
            if(r.userInput.inputType != type || d.manhattanLength() > 2) { printf("FAIL %s: type %x at %d,%d\n", fill, r.userInput.inputType, got.x(), got.y()); bad++; }
        };
        timeval tv{2, 0}; setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        QTest::touchEvent(&view, touch).press(0, QPoint(700, 900)); check(INPUT_TOUCH_PRESS, {700, 900});
        QTest::touchEvent(&view, touch).move(0, QPoint(1600, 1200)); check(INPUT_TOUCH_UPDATE, {1600, 1200});
        QTest::touchEvent(&view, touch).release(0, QPoint(1600, 1200)); check(INPUT_TOUCH_RELEASE, {1600, 1200});
        QTest::mousePress(&view, Qt::LeftButton, {}, {300, 500}); check(INPUT_PEN_PRESS, {300, 500});
        QTest::mouseMove(&view, {20, 500}); check(INPUT_PEN_UPDATE, {20, 500});
        QTest::mouseRelease(&view, Qt::LeftButton, {}, {20, 500}); check(INPUT_PEN_RELEASE, {20, 500});
        ::close(fd); QTest::qWait(100); delete item;
    }
    printf("scale: %d failures\n", bad);
    return bad != 0;
}
