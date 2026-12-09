// Renders the real launcher QML at 1620x2160 with the app folders in ./apps, offscreen, and saves OUT.
// With an app's name: launches it full screen, saves OUT-app.png, then kills it N times with a finger on the screen.
// Usage: launcher OUT.png [APP-ID [N]]
#include <QtTest/QTest>
#include <QGuiApplication>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickView>
#include <signal.h>
#include "AppLoadCoordinator.h"
#include "Launcher.h"
#include "AppLibrary.h"
#include "AppLoad.h"
#include "management.h"
#include "library.h"
#include "qtfb/FBController.h"
#include "qtfb/fbmanagement.h"

static FBController *find(QQuickItem *i) {
    if(auto *f = qobject_cast<FBController *>(i)) return f;
    for(auto *c : i->childItems()) if(auto *f = find(c)) return f;
    return nullptr;
}
int main(int argc, char **argv) {
    QGuiApplication a(argc, argv);
    appload::library::loadApplications();
    qtfb::management::start();
    qmlRegisterType<AppLoad>("net.asivery.AppLoad", 1, 0, "AppLoad");
    qmlRegisterType<AppLoadCoordinator>("net.asivery.AppLoad", 1, 0, "AppLoadCoordinator");
    qmlRegisterType<AppLoadLibrary>("net.asivery.AppLoad", 1, 0, "AppLoadLibrary");
    qmlRegisterType<AppLoadApplication>("net.asivery.AppLoad", 1, 0, "AppLoadApplication");
    qmlRegisterType<FBController>("net.asivery.Framebuffer", 1, 0, "FBController");
    qmlRegisterSingletonType<AppLoadLauncher>("net.asivery.AppLoad", 1, 0, "AppLoadLauncher", &AppLoadLauncher::qmlSingleton);
    QQuickView v; v.setResizeMode(QQuickView::SizeRootObjectToView); v.resize(1620, 2160);
    v.setSource(QUrl("qrc:/appload/qml/appload.qml"));
    if(!v.rootObject()) { for(auto &e : v.errors()) qWarning() << e; return 2; }
    v.show(); QTest::qWait(1500);
    v.rootObject()->setProperty("virtualKeyboardRef", QVariant::fromValue(new QQuickView)); // only its `active` is read
    QString out = argv[1];
    v.grabWindow().save(out);
    if(argc < 3) return 0;
    auto *touch = QTest::createTouchDevice();
    int n = argc > 3 ? atoi(argv[3]) : 1; long touches = 0;
    for(int k = 0; k < n; k++) {
        // Tap the app's icon: the delegates are found by name.
        std::function<QQuickItem *(QQuickItem *)> text = [&](QQuickItem *i) -> QQuickItem * {
            if(i->property("text").toString() == argv[2]) return i;
            for(auto *c : i->childItems()) if(auto *f = text(c)) return f;
            return nullptr; };
        auto *label = text(v.rootObject());
        if(!label) { qWarning() << "no such app"; return 3; }
        QPoint at = label->mapToScene(QPointF(label->width() / 2, -40)).toPoint();
        QTest::mouseClick(&v, Qt::LeftButton, {}, at);
        FBController *fb = nullptr; QElapsedTimer t; t.start();
        while(t.elapsed() < 15000 && !((fb = find(v.contentItem())) && fb->active())) QTest::qWait(20);
        if(!fb || !fb->active()) { qWarning() << "app did not start"; return 4; }
        QTest::qWait(k ? 300 : 2500);
        if(!k) v.grabWindow().save(QString(out).replace(".png", "-app.png"));
        QPointer<FBController> alive(fb);
        system(k % 2 ? "pkill -9 -f /puzzles" : "pkill -f /puzzles");
        int y = 600; t.start();
        QTest::touchEvent(&v, touch).press(0, QPoint(800, y));
        while(alive && t.elapsed() < 5000) { y = y > 1500 ? 600 : y + 9; QTest::touchEvent(&v, touch).move(0, QPoint(800, y)); touches++; QCoreApplication::processEvents(); QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); }
        QTest::touchEvent(&v, touch).release(0, QPoint(800, y));
        if(alive) { qWarning() << "window did not close"; return 5; }
        QTest::qWait(200);
    }
    printf("launcher: %s opened and killed %d times under touch, %ld touches\n", argv[2], n, touches);
}
