// SPDX-License-Identifier: GPL-3.0-or-later
#include "accent-bridge.h"
#include "qml-warning-test.h"

#include <QQmlAbstractUrlInterceptor>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QtTest>
#include <limits>
#include <memory>
#include <optional>

using namespace Qt::StringLiterals;

namespace {
class AppFiles : public QQmlAbstractUrlInterceptor {
    QUrl intercept(const QUrl &url, DataType) override {
        if (url.scheme() != u"qrc")
            return url;
        constexpr QLatin1StringView module("/qt/qml/IPut/App/");
        constexpr QLatin1StringView assets("/iput/");
        const auto path = url.path();
        if (path.startsWith(module))
            return QUrl::fromLocalFile(
                u"%1/IPut/App/%2"_s.arg(IPUT_QML_BUILD, path.mid(module.size())));
        if (path.startsWith(assets))
            return QUrl::fromLocalFile(u"%1/%2"_s.arg(IPUT_APP_SOURCE, path.mid(assets.size())));
        return url;
    }
};
} // namespace

// Virtual clock for the tooltip's stillness Timer. The real Timer gets an
// interval that never elapses during a test; each (re)start arms a deadline on
// this clock, and advance() fires the Timer once virtual time reaches it.
class StillnessClock : public QObject {
    Q_OBJECT

public:
    StillnessClock(QObject *timer, int delay) : m_timer(timer), m_delay(delay) {
        m_timer->setProperty("interval", std::numeric_limits<int>::max());
        const auto *meta = m_timer->metaObject();
        const auto running = meta->property(meta->indexOfProperty("running")).notifySignal();
        const auto arm = metaObject()->method(metaObject()->indexOfSlot("onRunningChanged()"));
        connect(m_timer, running, this, arm);
        onRunningChanged();
    }

    int delay() const { return m_delay; }

    void advance(int ms) {
        m_now += ms;
        if (m_deadline && m_now >= *m_deadline) {
            m_deadline.reset();
            m_timer->setProperty("running", false);
            QVERIFY(QMetaObject::invokeMethod(m_timer, "triggered"));
        }
    }

private slots:
    void onRunningChanged() {
        if (m_timer->property("running").toBool())
            m_deadline = m_now + m_delay;
        else
            m_deadline.reset();
    }

private:
    QObject *m_timer;
    int m_delay;
    qint64 m_now = 0;
    std::optional<qint64> m_deadline;
};

// One tooltip user: a hoverable, focusable item whose condition is the usual
// `hovered || activeFocus`, shown in its own window with a virtual clock.
struct Fixture {
    explicit Fixture(QQmlEngine &engine) {
        QQmlComponent component(&engine);
        component.setData(R"(
            import QtQuick
            import IPut.App
            Rectangle {
                width: 200
                height: 40
                activeFocusOnTab: true
                HoverHandler { id: hover }
                AppToolTip { text: "Tip"; visible: hover.hovered || parent.activeFocus }
            }
        )",
                          QUrl());
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        root.reset(component.create());
        target = qobject_cast<QQuickItem *>(root.get());
        QVERIFY2(target, qPrintable(component.errorString()));
        tip = target->findChild<QObject *>(u"appToolTip"_s);
        QVERIFY(tip);
        auto *timer = target->findChild<QObject *>(u"toolTipStillness"_s);
        QVERIFY(timer);
        const int delay = timer->property("interval").toInt();
        QVERIFY(delay > 0);
        clock = std::make_unique<StillnessClock>(timer, delay);

        window.resize(320, 200);
        target->setParentItem(window.contentItem());
        target->setPosition({40, 60});
        window.show();
        window.requestActivate();
        QTRY_VERIFY(window.isActive());
        // Qt drops a move to the cursor's current position, so every test
        // starts outside the item and enters it with a real move.
        moveTo(outside());
        ready = !tipShown();
    }

    bool tipShown() const { return tip->property("visible").toBool(); }
    QPoint inside(int dx = 0) const {
        return target->mapToScene({20.0 + dx, target->height() / 2}).toPoint();
    }
    static QPoint outside() { return {5, 150}; }
    void moveTo(const QPoint &point) { QTest::mouseMove(&window, point); }
    void advance(int ms) { clock->advance(ms); }
    int delay() const { return clock->delay(); }

    QQuickWindow window;
    std::unique_ptr<QObject> root;
    QQuickItem *target = nullptr;
    QObject *tip = nullptr;
    std::unique_ptr<StillnessClock> clock;
    bool ready = false;
};

class AppToolTipTest : public iput::test::QmlWarningTest {
    Q_OBJECT

private:
    AppFiles m_files;
    std::unique_ptr<QQmlEngine> m_engine;

    void setUpTestCase() override {
        qmlRegisterTypesAndRevisions<AccentBridge>("IPut.App", 1);
        qmlRegisterModule("IPut.App", 1, 0);
        m_engine = std::make_unique<QQmlEngine>();
        m_engine->addImportPath(IPUT_QML_BUILD);
        m_engine->addUrlInterceptor(&m_files);
    }

private slots:
    void movingPointerKeepsTipHidden() {
        Fixture f(*m_engine);
        QVERIFY(f.ready);
        f.moveTo(f.inside());
        for (int step = 1; step <= 8; ++step) {
            f.advance(f.delay() / 2);
            QVERIFY(!f.tipShown());
            f.moveTo(f.inside(step));
            QVERIFY(!f.tipShown());
        }
    }

    void stillPointerShowsTip() {
        Fixture f(*m_engine);
        QVERIFY(f.ready);
        f.moveTo(f.inside());
        QVERIFY(!f.tipShown());
        f.advance(f.delay());
        QVERIFY(f.tipShown());
    }

    void movingAfterShownKeepsTip() {
        Fixture f(*m_engine);
        QVERIFY(f.ready);
        f.moveTo(f.inside());
        f.advance(f.delay());
        QVERIFY(f.tipShown());
        for (int step = 1; step <= 4; ++step) {
            f.moveTo(f.inside(step * 10));
            f.advance(f.delay() / 2);
            QVERIFY(f.tipShown());
        }
    }

    void leavingHidesTip() {
        Fixture f(*m_engine);
        QVERIFY(f.ready);
        f.moveTo(f.inside());
        f.advance(f.delay());
        QVERIFY(f.tipShown());
        f.moveTo(Fixture::outside());
        QVERIFY(!f.tipShown());
        f.advance(f.delay());
        QVERIFY(!f.tipShown());
    }

    void focusWithoutHoverShowsTip() {
        Fixture f(*m_engine);
        QVERIFY(f.ready);
        f.target->forceActiveFocus(Qt::TabFocusReason);
        QVERIFY(f.target->hasActiveFocus());
        QVERIFY(!f.tipShown());
        f.advance(f.delay());
        QVERIFY(f.tipShown());
        f.target->setFocus(false);
        QVERIFY(!f.tipShown());
    }

    void rightPlacementKeepsTheTargetCenterline() {
        Fixture f(*m_engine);
        QVERIFY(f.ready);
        auto *controller = f.target->findChild<QObject *>();
        for (auto *candidate : f.target->findChildren<QObject *>())
            if (candidate->metaObject()->indexOfProperty("rightOfTarget") >= 0)
                controller = candidate;
        QVERIFY(controller);
        QVERIFY(controller->setProperty("rightOfTarget", true));
        f.target->forceActiveFocus(Qt::TabFocusReason);
        f.advance(f.delay());
        QVERIFY(f.tipShown());
        QTRY_VERIFY(f.tip->property("x").toReal() >= f.target->width());
        const auto y = f.tip->property("y").toReal();
        const auto height = f.tip->property("height").toReal();
        QVERIFY(qAbs(y + height / 2 - f.target->height() / 2) < 0.5);
    }
};

QTEST_MAIN(AppToolTipTest)
#include "tst_app_tooltip.moc"
