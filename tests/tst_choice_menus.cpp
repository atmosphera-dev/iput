// SPDX-License-Identifier: GPL-3.0-or-later
#include "accent-bridge.h"
#include "app-icon.h"
#include "app-session.h"
#include "browser-model.h"
#include "chooser-bridge.h"
#include "device-artwork.h"
#include "device-handle.h"
#include "draft-bridge.h"
#include "fixture.h"
#include "iput-dbus-contract.h"
#include "preview-player.h"
#include "qml-warning-test.h"
#include "settings-bridge.h"
#include "video-surface.h"

#include <QDBusMetaType>
#include <QDir>
#include <QDirIterator>
#include <QGuiApplication>
#include <QQmlAbstractUrlInterceptor>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QStyleHints>
#include <QtTest>
#include <functional>
#include <memory>

using namespace Qt::StringLiterals;

namespace {
// Load the app's real QML from the build tree; /iput assets stay in qrc.
class AppFiles : public QQmlAbstractUrlInterceptor {
    QUrl intercept(const QUrl &url, DataType) override {
        constexpr QLatin1StringView module("/qt/qml/IPut/App/");
        if (url.scheme() == u"qrc" && url.path().startsWith(module))
            return QUrl::fromLocalFile(
                u"%1/IPut/App/%2"_s.arg(IPUT_QML_BUILD, url.path().mid(module.size())));
        return url;
    }
};

bool isType(const QObject *object, QLatin1StringView type) {
    const auto name = QLatin1StringView(object->metaObject()->className());
    return name == type || name.startsWith(type + "_QML"_L1);
}

// Also true for QML components derived from the type (a FolderKindMenu is a ChoicePopup).
bool inheritsType(const QObject *object, QLatin1StringView type) {
    for (const auto *meta = object->metaObject(); meta; meta = meta->superClass()) {
        const auto name = QLatin1StringView(meta->className());
        if (name == type || name.startsWith(type + "_QML"_L1))
            return true;
    }
    return false;
}

QList<QQuickItem *> itemsOfType(QQuickItem *root, QLatin1StringView type) {
    QList<QQuickItem *> found;
    if (isType(root, type))
        found.append(root);
    for (auto *child : root->childItems())
        found.append(itemsOfType(child, type));
    return found;
}

QRectF sceneRect(const QQuickItem *item) {
    return item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
}

bool insideWindow(const QRectF &rect, const QQuickWindow &window) {
    constexpr qreal slack = 0.5;
    return rect.left() >= -slack && rect.top() >= -slack &&
           rect.right() <= window.width() + slack && rect.bottom() <= window.height() + slack;
}

// Scroll every enclosing Flickable until the item is inside the window.
void reveal(QQuickItem *item, const QQuickWindow &window) {
    for (auto *flick = item->parentItem(); flick; flick = flick->parentItem()) {
        if (flick->metaObject()->indexOfProperty("contentY") < 0 ||
            flick->metaObject()->indexOfProperty("contentHeight") < 0)
            continue;
        auto *content = qvariant_cast<QQuickItem *>(flick->property("contentItem"));
        if (!content)
            continue;
        const auto top = item->mapToItem(content, QPointF()).y();
        const auto range = flick->property("contentHeight").toReal() - flick->height();
        const auto target = top - (flick->height() - item->height()) / 2;
        flick->setProperty("contentY", qBound<qreal>(0, target, qMax<qreal>(0, range)));
    }
    QTRY_VERIFY(insideWindow(sceneRect(item), window));
}

QQuickItem *rowLabel(QQuickItem *row) {
    const auto text = row->property("text").toString();
    for (auto *item : itemsOfType(row, "QQuickText"_L1)) {
        if (item->property("text").toString() == text)
            return item;
    }
    return nullptr;
}

struct AppWindow {
    explicit AppWindow(const QString &state) {
        engine.addImportPath(IPUT_QML_BUILD);
        engine.addUrlInterceptor(&files);
        started = daemon.start(state) && server.registerService(iput::dbus::Service);
    }
    ~AppWindow() {
        window.reset();
        server.unregisterService(iput::dbus::Service);
        QDBusConnection::disconnectFromBus(busName);
    }

    QString busName = u"choice-menus-daemon"_s;
    QDBusConnection server = QDBusConnection::connectToBus(QDBusConnection::SessionBus, busName);
    FakeService daemon{server};
    bool started = false;
    IPut::Client::ServiceConnection connection{QDBusConnection::sessionBus()};
    AppSession session{connection};
    AppFiles files;
    QQmlEngine engine;
    std::unique_ptr<QQuickWindow> window;

    void show(QSize size) {
        QVERIFY(started);
        QQmlComponent component(&engine, u"IPut.App"_s, u"Main"_s);
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        window.reset(qobject_cast<QQuickWindow *>(component.create()));
        QVERIFY2(window, qPrintable(component.errorString()));
        window->resize(size);
        window->show();
        connection.start();
        QTRY_VERIFY(session.loaded());
        QTRY_COMPARE(window->size(), size);
    }

    QQuickItem *view(QLatin1StringView type) {
        const auto views = itemsOfType(window->contentItem(), type);
        return views.size() == 1 ? views.first() : nullptr;
    }

    // Every ChoicePopup whose trigger the user can reach on the current page.
    QList<QObject *> reachableMenus() {
        QList<QObject *> menus;
        // Popups are owned by their trigger; delegate-created triggers are only
        // reachable through the visual tree.
        QList<QObject *> objects = window->findChildren<QObject *>();
        std::function<void(QQuickItem *)> collect = [&](QQuickItem *item) {
            for (auto *child : item->children())
                if (!objects.contains(child))
                    objects.append(child);
            for (auto *child : item->childItems())
                collect(child);
        };
        collect(window->contentItem());
        for (auto *object : objects) {
            if (!inheritsType(object, "ChoicePopup"_L1))
                continue;
            auto *trigger = qvariant_cast<QQuickItem *>(object->property("trigger"));
            if (trigger && trigger->isVisible() && trigger->isEnabled() &&
                !object->property("options").toList().isEmpty())
                menus.append(object);
        }
        return menus;
    }
};

// True when the target is laid out under this point along a chain of visible
// ancestors, so a press there reaches it once layouts have settled.
bool underPointer(QQuickItem *at, const QQuickItem *target, QPoint point) {
    if (!at->isVisible() || !sceneRect(at).contains(point))
        return false;
    if (at == target)
        return true;
    const auto children = at->childItems();
    return std::any_of(children.rbegin(), children.rend(),
                       [&](QQuickItem *child) { return underPointer(child, target, point); });
}

// Click the item as the user does, once its layout has settled.
void clickWhenReachable(QQuickWindow &window, QQuickItem *target, const QString &name) {
    reveal(target, window);
    QPoint center;
    const auto reachable = [&] {
        center = sceneRect(target).center().toPoint();
        QTest::mouseMove(&window, center);
        return underPointer(window.contentItem(), target, center);
    };
    QTRY_VERIFY2(reachable(), qPrintable(name));
    // Controls can share a spot across pages; space the clicks so the second
    // is not a double click.
    const int apart = QGuiApplication::styleHints()->mouseDoubleClickInterval() + 1;
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, center, apart);
}

QQuickItem *menuRow(QObject *menu, int index) {
    auto *list = qvariant_cast<QQuickItem *>(menu->property("contentItem"));
    if (!list)
        return nullptr;
    constexpr int contain = 4; // ListView.Contain
    QMetaObject::invokeMethod(list, "positionViewAtIndex", Q_ARG(int, index), Q_ARG(int, contain));
    QQuickItem *row = nullptr;
    QMetaObject::invokeMethod(list, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, row),
                              Q_ARG(int, index));
    return row;
}

// Open the menu from its trigger, as the user does, and check that every row
// shows its whole label and the menu stays inside the window.
void verifyMenu(QQuickWindow &window, QObject *menu) {
    auto *trigger = qvariant_cast<QQuickItem *>(menu->property("trigger"));
    QVERIFY(trigger);
    const auto name = u"%1 (%2 %3)"_s.arg(menu->objectName(),
                                          QLatin1StringView(trigger->metaObject()->className()),
                                          trigger->property("text").toString());
    clickWhenReachable(window, trigger, name);
    if (QTest::currentTestFailed())
        return;
    QTRY_VERIFY2(menu->property("opened").toBool(), qPrintable(name));

    auto *frame = qvariant_cast<QQuickItem *>(menu->property("background"));
    QVERIFY(frame);
    const auto menuRect = sceneRect(frame);
    QVERIFY2(insideWindow(menuRect, window), qPrintable(name));
    const auto triggerRect = sceneRect(trigger);
    QVERIFY2(menuRect.width() + 0.5 >= triggerRect.width(), qPrintable(name));
    const bool leftAligned = qAbs(menuRect.left() - triggerRect.left()) < 1;
    const bool rightAligned = qAbs(menuRect.right() - triggerRect.right()) < 1;
    QVERIFY2(leftAligned || rightAligned, qPrintable(name));
    if (!leftAligned && !menu->property("anchorRight").toBool()) {
        const auto margins = menu->property("margins").toReal();
        QVERIFY2(triggerRect.left() + menuRect.width() > window.width() - margins,
                 qPrintable(name));
    }

    auto *list = qvariant_cast<QQuickItem *>(menu->property("contentItem"));
    QVERIFY(list);
    const int count = list->property("count").toInt();
    QCOMPARE(count, menu->property("options").toList().size());
    for (int index = 0; index < count; ++index) {
        QQuickItem *row = nullptr;
        QTRY_VERIFY((row = menuRow(menu, index)));
        QTRY_VERIFY(row->width() > 0);
        const auto what =
            u"%1 row %2: %3"_s.arg(name).arg(index).arg(row->property("text").toString());
        auto *label = rowLabel(row);
        QVERIFY2(label, qPrintable(what));
        QTRY_VERIFY2(!label->property("truncated").toBool(), qPrintable(what));
        QVERIFY2(label->implicitWidth() <= label->width() + 0.5, qPrintable(what));
        QVERIFY2(row->implicitWidth() <= row->width() + 0.5, qPrintable(what));
        QVERIFY2(insideWindow(sceneRect(row), window), qPrintable(what));
    }
    QTest::keyClick(&window, Qt::Key_Escape);
    QTRY_VERIFY(!menu->property("visible").toBool());
}
QList<QQuickItem *> visibleSelects(QQuickItem *root) {
    QList<QQuickItem *> selects;
    for (auto *item : itemsOfType(root, "FolderKindPicker"_L1)) {
        if (item->isVisible())
            selects.append(item);
    }
    return selects;
}

// The select shows its current value inside, whole, and nothing beside it
// repeats that value.
void verifySelect(QQuickItem *select) {
    auto *value = select->findChild<QQuickItem *>(u"selectValue"_s);
    QVERIFY(value && value->isVisible());
    const auto labels = select->property("labels").toStringList();
    const auto shown = value->property("text").toString();
    QCOMPARE(shown, labels.value(select->property("currentIndex").toInt()));
    QCOMPARE(select->property("tooltip").toString(), u"Folder kind"_s);
    QTRY_VERIFY2(
        !value->property("truncated").toBool(),
        qPrintable(shown + u" %1 of %2"_s.arg(value->width()).arg(value->implicitWidth())));
    QVERIFY2(value->implicitWidth() <= value->width() + 0.5, qPrintable(shown));
    for (auto *sibling : select->parentItem()->childItems()) {
        if (sibling == select || !isType(sibling, "QQuickText"_L1))
            continue;
        QVERIFY2(!sibling->isVisible() || sibling->property("text").toString() != shown,
                 qPrintable(shown + u" repeated beside the select"_s));
    }
}
} // namespace

class ChoiceMenusTest : public iput::test::QmlWarningTest {
    Q_OBJECT

private:
    void setUpTestCase() override {
        qDBusRegisterMetaType<Rows>();
        qDBusRegisterMetaType<QList<QDBusObjectPath>>();
        qmlRegisterTypesAndRevisions<
            AccentBridge, iput::app::AppIcon, AppSession, BrowserModel, BrowserActions, BrowserRow,
            ChooserBridge, ChooserControl, ChoiceCatalog, ColorSelection, DeviceArtwork,
            DeviceHandle, DeviceListModel, EditDraft, NoticeModel, SaveDraft, PreviewPlayer,
            SettingsPanel, SetupWizard, StatusModel, iput::preview::VideoSurface>("IPut.App", 1);
        qmlRegisterModule("IPut.App", 1, 0);
    }

    static QSize windowSize(bool minimum) {
        return minimum ? QSize(1100, 600) : QSize(1280, 800); // Theme minimum / window size
    }

private slots:
    void menusShowWholeLabelsInsideTheWindow_data() {
        QTest::addColumn<bool>("minimum");
        QTest::newRow("default") << false;
        QTest::newRow("minimum") << true;
    }

    void menusShowWholeLabelsInsideTheWindow() {
        QFETCH(bool, minimum);
        AppWindow app(u"idle"_s);
        app.show(windowSize(minimum));
        if (QTest::currentTestFailed())
            return;
        QStringList opened;
        const auto sweep = [&] {
            for (auto *menu : app.reachableMenus()) {
                verifyMenu(*app.window, menu);
                if (QTest::currentTestFailed())
                    return;
                opened.append(menu->objectName());
            }
        };
        for (int page : {0, 1, 2}) {
            app.window->setProperty("page", page);
            if (page == 2) {
                auto *settings = app.view("SettingsView"_L1);
                QVERIFY(settings);
                QVERIFY(QMetaObject::invokeMethod(settings, "showLibraryFolders"));
                QTRY_VERIFY(!itemsOfType(settings, "FolderKindPicker"_L1).isEmpty());
            }
            if (page == 1) {
                auto *library = app.view("LibraryView"_L1);
                QVERIFY(library);
                QTRY_VERIFY(
                    library->findChild<QQuickItem *>(u"libraryDevicePicker"_s)->isVisible());
                QTRY_VERIFY(library->findChild<QQuickItem *>(u"libraryOpenFolder"_s)->isEnabled());
                QTRY_VERIFY(library->findChild<QQuickItem *>(u"libraryAddFolder"_s)->isEnabled());
            }
            sweep();
            if (QTest::currentTestFailed())
                return;
        }
        for (const auto &menu :
             {u"libraryScopeMenu"_s, u"libraryViewMenu"_s, u"libraryDeviceMenu"_s,
              u"libraryOpenFolderMenu"_s, u"libraryAddFolderMenu"_s, u"folderKindMenu"_s})
            QVERIFY2(opened.contains(menu), qPrintable(menu + u" was not opened"_s));
    }

    void wizardFolderKindMenuShowsWholeLabels_data() { menusShowWholeLabelsInsideTheWindow_data(); }

    void wizardFolderKindMenuShowsWholeLabels() {
        QFETCH(bool, minimum);
        AppWindow app(u"scanning-library"_s);
        app.show(windowSize(minimum));
        if (QTest::currentTestFailed())
            return;
        QTRY_VERIFY(app.view("DeviceWizard"_L1));
        QList<QObject *> menus;
        QTRY_VERIFY(!(menus = app.reachableMenus()).isEmpty());
        QStringList opened;
        for (auto *menu : menus) {
            verifyMenu(*app.window, menu);
            if (QTest::currentTestFailed())
                return;
            opened.append(menu->objectName());
        }
        QVERIFY(opened.contains(u"folderKindMenu"_s));
    }

    void selectShowsItsValueInside_data() { menusShowWholeLabelsInsideTheWindow_data(); }

    void selectShowsItsValueInside() {
        QFETCH(bool, minimum);
        AppWindow app(u"idle"_s);
        app.show(windowSize(minimum));
        if (QTest::currentTestFailed())
            return;
        app.window->setProperty("page", 2);
        auto *settings = app.view("SettingsView"_L1);
        QVERIFY(settings);
        QVERIFY(QMetaObject::invokeMethod(settings, "showLibraryFolders"));
        QList<QQuickItem *> selects;
        // One kind select per folder row.
        QTRY_VERIFY((selects = visibleSelects(settings)).size() >= 2);
        for (auto *select : selects) {
            verifySelect(select);
            if (QTest::currentTestFailed())
                return;
        }

        auto *select = selects.first();
        auto *menu = select->findChild<QObject *>(u"folderKindMenu"_s);
        QVERIFY(menu);
        const auto folder = select->property("folderPath").toString();
        QVERIFY(!folder.isEmpty());
        const int current = select->property("currentIndex").toInt();
        const auto labels = select->property("labels").toStringList();
        QVERIFY(labels.size() > 1);
        const int target = current == 0 ? 1 : 0;
        clickWhenReachable(*app.window, select, u"folder kind select"_s);
        QTRY_VERIFY(menu->property("opened").toBool());
        QQuickItem *row = nullptr;
        QTRY_VERIFY((row = menuRow(menu, target)));
        clickWhenReachable(*app.window, row, labels.at(target));
        // The row may be rebuilt for the new kind; find its select again.
        const auto selectFor = [&]() -> QQuickItem * {
            for (auto *candidate : visibleSelects(settings))
                if (candidate->property("folderPath").toString() == folder)
                    return candidate;
            return nullptr;
        };
        const auto shows = [&](const QString &label) {
            auto *now = selectFor();
            auto *value = now ? now->findChild<QQuickItem *>(u"selectValue"_s) : nullptr;
            return value && value->property("text").toString() == label;
        };
        QTRY_VERIFY(shows(labels.at(target)));
        verifySelect(selectFor());
    }

    void selectShowsAMutedPlaceholder() {
        AppFiles files;
        QQmlEngine engine;
        engine.addImportPath(IPUT_QML_BUILD);
        engine.addUrlInterceptor(&files);
        QQmlComponent component(&engine);
        component.setData(R"(
            import IPut.App
            ChoiceBox { purpose: "Folder kind"; labels: ["Music", "Music videos"]; currentIndex: -1 }
        )",
                          QUrl());
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        std::unique_ptr<QObject> select(component.create());
        QVERIFY2(select, qPrintable(component.errorString()));
        auto *value = select->findChild<QQuickItem *>(u"selectValue"_s);
        QVERIFY(value);
        QCOMPARE(value->property("text").toString(), u"Choose..."_s);
        auto *theme = engine.singletonInstance<QObject *>(u"IPut.App"_s, u"Theme"_s);
        QVERIFY(theme);
        QCOMPARE(value->property("color").value<QColor>(),
                 theme->property("muted").value<QColor>());
    }

    // ChoicePopup owns its width; a caller-supplied width is how labels got cut.
    void noCallerPassesAMenuWidth() {
        static const QRegularExpression widthArgument(uR"(\bopenFor\s*\(\s*[^)\s])"_s);
        static const QRegularExpression definition(uR"(function\s+openFor\s*\(\s*\))"_s);
        QDirIterator files(QStringLiteral(IPUT_APP_SOURCE "/qml"), {u"*.qml"_s}, QDir::Files);
        int checked = 0;
        bool defined = false;
        while (files.hasNext()) {
            QFile file(files.next());
            QVERIFY(file.open(QIODevice::ReadOnly));
            const auto source = QString::fromUtf8(file.readAll());
            const auto match = widthArgument.match(source);
            QVERIFY2(!match.hasMatch(), qPrintable(file.fileName() + u": "_s + match.captured()));
            defined = defined || definition.match(source).hasMatch();
            ++checked;
        }
        QVERIFY(checked > 0);
        QVERIFY(defined);
    }
};

QTEST_MAIN(ChoiceMenusTest)
#include "tst_choice_menus.moc"
