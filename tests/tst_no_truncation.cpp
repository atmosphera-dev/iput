// SPDX-License-Identifier: GPL-3.0-or-later
// Regression guard: no text is cut off when there is room for it. The whole app runs against
// the in-process fake daemon with long multilingual content at the default 1280x800 window and
// at the 1100x600 minimum; every screen, state, menu and dialog is walked.
#include "accent-bridge.h"
#include "app-icon.h"
#include "app-session.h"
#include "browser-model.h"
#include "chooser-bridge.h"
#include "device-artwork.h"
#include "device-handle.h"
#include "draft-bridge.h"
#include "fixture.h"
#include "files-view-fixture.h"
#include "iput-dbus-contract.h"
#include "preview-player.h"
#include "qml-warning-test.h"
#include "settings-bridge.h"
#include "video-surface.h"

#include <private/qqmlcontextdata_p.h>
#include <private/qqmldata_p.h>

#include <QDBusMetaType>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QQmlAbstractUrlInterceptor>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlProperty>
#include <QQuickItem>
#include <QQuickWindow>
#include <QtQuickTest/quicktest.h>
#include <QScopeGuard>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QtTest>
#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <vector>

using namespace Qt::StringLiterals;

namespace {
const auto BlueGuid = u"000A270021000001"_s;
const auto TestGuid = u"000A270021000002"_s;
const auto BlueName = u"Плеер Александры (iPod Classic 160 ГБ)"_s;
const auto TestName = u"健二の真っ黒な iPod Classic"_s;

class AppFiles : public QQmlAbstractUrlInterceptor {
public:
    QString themeFile;

private:
    QUrl intercept(const QUrl &url, DataType) override {
        constexpr QLatin1StringView modulePath("/qt/qml/IPut/App/");
        if (url.fileName() == u"Theme.qml"_s && !themeFile.isEmpty())
            return QUrl::fromLocalFile(themeFile);
        if (url.scheme() == u"qrc" && url.path().startsWith(modulePath))
            return QUrl::fromLocalFile(
                u"%1/IPut/App/%2"_s.arg(IPUT_QML_BUILD, url.path().mid(modulePath.size())));
        return url;
    }
};

// Where an item is declared: "ItemRow.qml:120". The QML engine keeps this per object.
QString declaredAt(const QObject *object) {
    const auto *data = QQmlData::get(object);
    if (!data || !data->outerContext)
        return {};
    return u"%1:%2"_s.arg(QFileInfo(data->outerContext->url().path()).fileName())
        .arg(data->lineNumber);
}

// The layer an item belongs to: the window content (null) or one open popup.
const QQuickItem *layerOf(const QQuickItem *item) {
    for (auto *at = item; at; at = at->parentItem()) {
        if (at->inherits("QQuickPopupItem"))
            return at;
    }
    return nullptr;
}

// ChoicePopup or a component built on it, such as FolderKindMenu.
bool isChoicePopup(const QObject *object) {
    for (auto *meta = object->metaObject(); meta; meta = meta->superClass()) {
        if (QByteArray(meta->className()).startsWith("ChoicePopup"))
            return true;
    }
    return false;
}

QString popupName(const QObject *popup) {
    return popup->objectName().isEmpty() ? declaredAt(popup) : popup->objectName();
}

// The declaration plus the use site of the reusable component it belongs to, for example
// "ActionButton.qml:80 in BreadcrumbBar.qml:68", and the popup it is shown in.
QString itemKey(const QQuickItem *item) {
    auto own = declaredAt(item);
    const auto file = own.section(u':', 0, 0);
    for (auto *parent = item->parentItem(); parent; parent = parent->parentItem()) {
        const auto at = declaredAt(parent);
        if (!at.isEmpty() && at.section(u':', 0, 0) != file) {
            own += u" in "_s + at;
            break;
        }
    }
    if (const auto *layer = layerOf(item); layer && layer->parent())
        own += u" @ "_s + popupName(layer->parent());
    return own;
}

QString typeName(const QObject *object) {
    QString name = QString::fromLatin1(object->metaObject()->className());
    name = name.section(u"_QML"_s, 0, 0);
    if (name.startsWith(u"QQuick"_s))
        name = name.mid(6);
    return name;
}

QString itemPath(const QQuickItem *item) {
    QStringList parts;
    for (auto *at = item; at && at->parentItem(); at = at->parentItem()) {
        if (!at->objectName().isEmpty()) {
            parts.prepend(at->objectName());
            break;
        }
        parts.prepend(typeName(at));
    }
    while (parts.size() > 6)
        parts.removeAt(1);
    return parts.join(u'/');
}

qreal effectiveOpacity(const QQuickItem *item) {
    qreal opacity = 1;
    for (; item; item = item->parentItem())
        opacity *= item->opacity();
    return opacity;
}

// The part of an item a user can see: inside the window and every clipping ancestor. A text
// squeezed to zero width still counts: it is where its value should be.
QRectF shownRect(const QQuickItem *item, const QQuickWindow &window) {
    auto rect = item->mapRectToScene(
        QRectF(0, 0, std::max<qreal>(item->width(), 1), std::max<qreal>(item->height(), 1)));
    rect &= QRectF(QPointF(), window.size());
    for (auto *parent = item->parentItem(); parent && !rect.isEmpty();
         parent = parent->parentItem()) {
        if (parent->clip())
            rect &= parent->mapRectToScene(parent->boundingRect());
    }
    return rect;
}

bool shown(const QQuickItem *item, const QQuickWindow &window) {
    return item->isVisible() && effectiveOpacity(item) > 0.01 && !shownRect(item, window).isEmpty();
}

bool interactive(const QQuickItem *item) {
    return item->inherits("QQuickAbstractButton") || item->inherits("QQuickTextInput") ||
           item->inherits("QQuickTextEdit") || item->inherits("QQuickSlider");
}

bool contains(const QQuickItem *ancestor, const QQuickItem *item) {
    for (auto *at = item; at; at = at->parentItem()) {
        if (at == ancestor)
            return true;
    }
    return false;
}

template <typename Visit> void walk(QQuickItem *item, Visit visit) {
    if (!item->isVisible())
        return;
    visit(item);
    for (auto *child : item->childItems())
        walk(child, visit);
}

// Every popup of the window. View delegates are not QObject children of the window, so
// the visual tree is searched as well.
QList<QObject *> popups(QQuickWindow &window) {
    QList<QObject *> found;
    const auto collect = [&found](const QObject *root) {
        for (auto *object : root->findChildren<QObject *>()) {
            if (object->inherits("QQuickPopup") && !found.contains(object))
                found.append(object);
        }
    };
    collect(&window);
    walk(window.contentItem(), [&](QQuickItem *item) { collect(item); });
    return found;
}

QList<QQuickItem *> itemsOfType(QQuickItem *root, const char *type) {
    QList<QQuickItem *> found;
    walk(root, [&](QQuickItem *item) {
        if (QByteArray(item->metaObject()->className()).startsWith(type))
            found.append(item);
    });
    return found;
}

QQuickItem *buttonWithText(QQuickItem *root, const QString &text) {
    QQuickItem *found = nullptr;
    walk(root, [&](QQuickItem *item) {
        if (!found && item->inherits("QQuickAbstractButton") &&
            item->property("text").toString() == text)
            found = item;
    });
    return found;
}

// Theme columns: the widest a column can be at the minimum window. A text may be cut off at
// 1100x600 only when its natural width exceeds the column it lives in.
struct Column {
    const char *where; // itemKey prefix
    std::function<qreal(const QObject &theme)> width;
};

qreal themeValue(const QObject &theme, const char *name) {
    return theme.property(name).toReal();
}

// The content lane at the minimum window: window minus rail and list insets.
qreal minimumLane(const QObject &theme) {
    return themeValue(theme, "minimumWidth") - themeValue(theme, "railWidth") -
           2 * themeValue(theme, "listInset");
}

const Column columns[] = {
    {"ChoiceDelegate.qml", [](const QObject &t) { return themeValue(t, "pickerMaxWidth"); }},
    {"DevicePicker.qml", [](const QObject &t) { return themeValue(t, "pickerMaxWidth"); }},
    {"BreadcrumbBar.qml:", [](const QObject &t) { return themeValue(t, "pickerMaxWidth"); }},
    {"FolderRow.qml", [](const QObject &t) { return minimumLane(t) / 2; }},
    {"DeviceView.qml", [](const QObject &t) { return minimumLane(t) / 2; }},
    {"Sidebar.qml", [](const QObject &t) { return themeValue(t, "railWidth"); }},
    {"SourceButton.qml", [](const QObject &t) { return themeValue(t, "railWidth"); }},
};

// An ItemRow's text column at the minimum window, from Theme: the row minus padding, artwork,
// gaps and the fixed lanes of its kind. A revealed device row also gives way to its actions,
// which are sized by their buttons.
qreal itemRowColumn(const QQuickItem *text, const QObject &t) {
    const QQuickItem *column = text;
    const QQuickItem *row = nullptr;
    for (; column && column->parentItem(); column = column->parentItem()) {
        auto *candidate = column->parentItem()->parentItem();
        if (candidate && QByteArray(candidate->metaObject()->className()).startsWith("ItemRow")) {
            row = candidate;
            break;
        }
    }
    if (!row)
        return -1;
    const auto lanes = column->parentItem()->childItems();
    const bool video = lanes.value(0) && lanes.value(0)->property("video").toBool();
    auto width = minimumLane(t) - 2 * themeValue(t, "rowPadding") -
                 themeValue(t, video ? "thumbWidth" : "coverSize") - themeValue(t, "measureWidth") -
                 themeValue(t, "playsWidth");
    if (row->property("library").toBool())
        return width - 6 * themeValue(t, "rowGap") - themeValue(t, "libraryRowActionsWidth") -
               themeValue(t, "libraryRowStatusWidth") - themeValue(t, "sizeMeasure");
    width -= 4 * themeValue(t, "rowGap") + themeValue(t, "rowStatusWidth");
    const auto *actions = lanes.value(lanes.indexOf(const_cast<QQuickItem *>(column)) + 1);
    if (actions && actions->isVisible())
        width -= themeValue(t, "rowGap") + actions->width();
    return width;
}

qreal columnWidth(const QString &key, const QQuickItem *item, const QObject &theme) {
    if (key.startsWith(u"ItemRow.qml"_s))
        return itemRowColumn(item, theme);
    for (const auto &column : columns) {
        if (key.startsWith(QLatin1StringView(column.where)))
            return column.width(theme);
    }
    return -1;
}

// The one allowance for long content, used only for paths: a middle-elided path keeps its folder
// and file name visible and carries the full absolute path in its accessible name or tooltip.
bool middleElidedPathWithFullPath(const QQuickItem *text) {
    constexpr int elideMiddle = 2; // Text.ElideMiddle
    if (text->property("elide").toInt() != elideMiddle)
        return false;
    const auto tail = text->property("text").toString().section(u'/', 1);
    if (tail.isEmpty())
        return false;
    QStringList full{QQmlProperty::read(text, u"Accessible.name"_s, qmlContext(text)).toString()};
    for (auto *child : text->findChildren<QObject *>()) {
        if (child->inherits("QQuickToolTip"))
            full.append(child->property("text").toString());
    }
    return std::any_of(full.cbegin(), full.cend(), [&](const QString &path) {
        return path.startsWith(u'/') && path.endsWith(u'/' + tail);
    });
}

struct Finding {
    QStringList messages;
};

class Sweep {
public:
    Sweep(QQuickWindow &window, const QObject &theme) : m_window(window), m_theme(theme) {}

    bool minimum = false;
    bool popupsOnly = false; // While a menu is open, check only the popup layer.
    QString screen;
    std::map<QString, Finding> findings;

    void check() {
        QTest::qWait(150);
        QCoreApplication::processEvents();
        checkTexts();
        checkPopups();
        checkOverlaps();
    }

private:
    void add(const QString &check, const QString &key, const QString &detail) {
        auto &finding = findings[check + u" "_s + key];
        const auto message = u"%1 > %2"_s.arg(screen, detail);
        if (!finding.messages.contains(message))
            finding.messages.append(message);
    }

    void checkTexts() {
        walk(m_window.contentItem(), [&](QQuickItem *item) {
            if (!item->inherits("QQuickText") || !shown(item, m_window) ||
                (popupsOnly && !layerOf(item)))
                return;
            const auto elide = item->property("elide").toInt();
            if (elide == 3 /* Text.ElideNone */ || !item->property("truncated").toBool() ||
                middleElidedPathWithFullPath(item))
                return;
            const auto key = itemKey(item);
            const auto text = item->property("text").toString();
            const auto natural = item->implicitWidth();
            const auto detail = u"%1 > \"%2\" (natural %3, shown %4)"_s.arg(itemPath(item), text)
                                    .arg(natural, 0, 'f', 1)
                                    .arg(item->width(), 0, 'f', 1);
            if (!minimum) {
                add(u"truncated-1280"_s, key, detail);
                return;
            }
            const auto column = columnWidth(key, item, m_theme);
            if (column < 0)
                add(u"truncated-1100"_s, key, detail + u" (no Theme column)"_s);
            else if (natural <= column)
                add(u"truncated-1100"_s, key,
                    detail + u" (fits the %1 px Theme column)"_s.arg(column, 0, 'f', 0));
        });
    }

    void checkPopups() {
        const QRectF bounds(QPointF(), m_window.size());
        for (auto *popup : popups(m_window)) {
            if (!popup->property("opened").toBool())
                continue;
            auto *parent = popup->property("parent").value<QQuickItem *>();
            if (!parent)
                continue;
            const QRectF local(popup->property("x").toReal(), popup->property("y").toReal(),
                               popup->property("width").toReal(),
                               popup->property("height").toReal());
            const auto rect = parent->mapRectToScene(local);
            if (!bounds.adjusted(-0.5, -0.5, 0.5, 0.5).contains(rect))
                add(u"popup-outside"_s, declaredAt(popup),
                    u"%1 at %2,%3 %4x%5"_s.arg(typeName(popup))
                        .arg(rect.x())
                        .arg(rect.y())
                        .arg(rect.width())
                        .arg(rect.height()));
        }
    }

    void checkOverlaps() {
        QList<QQuickItem *> controls;
        walk(m_window.contentItem(), [&](QQuickItem *item) {
            if (interactive(item) && item->isEnabled() && shown(item, m_window) &&
                (!popupsOnly || layerOf(item)))
                controls.append(item);
        });
        for (qsizetype i = 0; i < controls.size(); ++i) {
            for (qsizetype j = i + 1; j < controls.size(); ++j) {
                auto *a = controls.at(i), *b = controls.at(j);
                if (layerOf(a) != layerOf(b) || contains(a, b) || contains(b, a))
                    continue;
                const auto overlap = shownRect(a, m_window) & shownRect(b, m_window);
                if (overlap.width() <= 1 || overlap.height() <= 1)
                    continue;
                auto keys = QStringList{itemKey(a), itemKey(b)};
                keys.sort();
                add(u"overlap"_s, keys.join(u" & "_s),
                    u"%1 \"%2\" & %3 \"%4\""_s.arg(itemPath(a), a->property("text").toString(),
                                                   itemPath(b), b->property("text").toString()));
            }
        }
    }

    QQuickWindow &m_window;
    const QObject &m_theme;
};

// Known failures on main. Each fixing branch removes its rows; the guard then proves the fix.
struct Known {
    const char *test;
    const char *key;
    const char *owner;
};

const std::vector<Known> known = {};

struct App {
    explicit App(const QString &state)
        : bus(QDBusConnection::connectToBus(QDBusConnection::SessionBus, busName(state))),
          daemon(bus) {
        engine.addImportPath(IPUT_QML_BUILD);
        engine.addUrlInterceptor(&files);
    }
    ~App() {
        window.reset();
        bus.unregisterService(iput::dbus::Service);
        QDBusConnection::disconnectFromBus(busName(m_state));
    }

    static QString busName(const QString &state) { return u"no-truncation-"_s + state; }

    // "syncing" starts idle, stages the long items, then holds a sync on its first item so the
    // sweep sees the same syncing screen throughout.
    bool start(const QString &state) {
        m_state = state;
        const bool syncing = state == u"syncing"_s;
        if (!daemon.start(syncing ? u"idle"_s : state) || !bus.registerService(iput::dbus::Service))
            return false;
        if (state != u"wizard"_s)
            longIds = daemon.addLongTextContent();
        for (const auto &[guid, name] : {std::pair{BlueGuid, BlueName}, {TestGuid, TestName}}) {
            for (auto *device : daemon.findChildren<FakeDevice *>()) {
                if (!device->path().path().endsWith(guid) || state == u"wizard"_s)
                    continue;
                QString revision;
                device->GetSettings(revision);
                device->UpdateSettings(revision, u"{\"name\":\"%1\"}"_s.arg(name));
                if (guid != BlueGuid || longIds.isEmpty())
                    continue;
                device->Stage(longIds);
                if (!syncing)
                    continue;
                const auto staged = [device] {
                    for (const auto &row : device->ListStaging(u"songs"_s, {})) {
                        if (row.value(u"title"_s).toString().contains(u"Поворот"_s))
                            return device->property("CanSync").toBool();
                    }
                    return false;
                };
                if (!QTest::qWaitFor(staged, 5000))
                    return false;
                daemon.holdSync(true);
                device->Sync();
            }
        }
        return true;
    }

    void load() {
        QQmlComponent component(&engine, u"IPut.App"_s, u"Main"_s);
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        window.reset(qobject_cast<QQuickWindow *>(component.create()));
        QVERIFY2(window, qPrintable(component.errorString()));
        connection.start();
        QTRY_VERIFY_WITH_TIMEOUT(session.loaded(), 15000);
        window->requestActivate();
    }

    void forceColorScheme(bool dark) {
        // Like the playlist-editor fixture: offscreen QPA ignores platform scheme requests.
        // Substitute that one platform input, keeping every production palette expression.
        QVERIFY(theme.isValid());
        QFile source(u"%1/IPut/App/Theme.qml"_s.arg(IPUT_QML_BUILD));
        QVERIFY(source.open(QIODevice::ReadOnly));
        auto contents = source.readAll();
        const QByteArray binding = "Application.styleHints.colorScheme === Qt.ColorScheme.Dark";
        QCOMPARE(contents.count(binding), 1);
        contents.replace(binding, dark ? "true" : "false");
        files.themeFile = theme.filePath(u"Theme.qml"_s);
        QFile destination(files.themeFile);
        QVERIFY(destination.open(QIODevice::WriteOnly));
        QCOMPARE(destination.write(contents), contents.size());
    }

    QDBusConnection bus;
    FakeService daemon;
    QStringList longIds;
    IPut::Client::ServiceConnection connection{QDBusConnection::sessionBus()};
    AppSession session{connection};
    AppFiles files;
    QTemporaryDir theme;
    QQmlEngine engine;
    std::unique_ptr<QQuickWindow> window;
    QString m_state;
};

class RenamePublicationObserver : public QObject {
    Q_OBJECT
public:
    QStringList events;
public slots:
    void propertiesChanged(const QString &, const QVariantMap &properties, const QStringList &) {
        if (properties.contains(u"IpodName"_s))
            events.append(u"name:"_s + properties.value(u"IpodName"_s).toString());
    }
    void finished(const QString &, const QString &, const QString &) {
        events.append(u"finished"_s);
    }
};

void click(QQuickWindow &window, QQuickItem *target) {
    QVERIFY(QQuickTest::qWaitForPolish(&window));
    const auto center = target->mapToScene(target->boundingRect().center()).toPoint();
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, center);
}

bool waitLoaded(BrowserModel *model) {
    return QTest::qWaitFor([model] { return model->loaded(); }, 5000);
}

QRectF textPosition(QQuickItem *field, int position) {
    QRectF rectangle;
    if (!QMetaObject::invokeMethod(field, "positionToRectangle", Q_RETURN_ARG(QRectF, rectangle),
                                   Q_ARG(int, position)))
        return {};
    // TextInput returns layout coordinates here, before its content padding.
    return rectangle.translated(field->property("leftPadding").toReal(),
                                field->property("topPadding").toReal());
}

bool textPositionVisible(QQuickItem *field, int position) {
    const auto rectangle = textPosition(field, position);
    return rectangle.isValid() &&
           rectangle.left() >= field->property("leftPadding").toReal() - 0.5 &&
           rectangle.right() <= field->width() - field->property("rightPadding").toReal() + 1;
}
} // namespace

class NoTruncationTest : public iput::test::QmlWarningTest {
    Q_OBJECT
    QSet<QString> m_openedMenus;

private:
    void setUpTestCase() override {
        qDBusRegisterMetaType<Rows>();
        qDBusRegisterMetaType<QList<QDBusObjectPath>>();
        qmlRegisterTypesAndRevisions<
            AccentBridge, iput::app::AppIcon, AppSession, BrowserModel, BrowserActions, BrowserRow,
            ChooserBridge, ChooserControl, ChoiceCatalog, ColorSelection, DeviceArtwork,
            DeviceHandle, DeviceListModel, EditDraft, NoticeModel, SaveDraft, PlaylistDraft,
            SettingsPanel, PreviewPlayer, SetupWizard, StatusModel, iput::preview::VideoSurface>(
            "IPut.App", 1);
        qmlRegisterModule("IPut.App", 1, 0);
        QDesktopServices::setUrlHandler(u"file"_s, this, "ignoreUrl");
    }

    // Open every menu whose trigger is on screen, check it, and close it again.
    void sweepMenus(App &app, Sweep &sweep) {
        auto &window = *app.window;
        const auto base = sweep.screen;
        for (auto *popup : popups(window)) {
            if (!isChoicePopup(popup))
                continue;
            auto *trigger = popup->property("trigger").value<QQuickItem *>();
            if (!trigger || !trigger->isEnabled() || !shown(trigger, window))
                continue;
            click(window, trigger);
            if (!QTest::qWaitFor([popup] { return popup->property("opened").toBool(); }, 1000))
                continue;
            const auto menu = popupName(popup);
            m_openedMenus.insert(menu);
            sweep.screen = base + u" > menu "_s + menu;
            sweep.popupsOnly = true;
            sweep.check();
            sweep.popupsOnly = false;
            QMetaObject::invokeMethod(popup, "close");
            QTRY_VERIFY(!popup->property("visible").toBool());
        }
        sweep.screen = base;
    }

    void sweepScreen(App &app, Sweep &sweep, const QString &screen) {
        sweep.screen = screen;
        sweep.check();
        sweepMenus(app, sweep);
    }

    BrowserModel *openLibrary(App &app) {
        auto &window = *app.window;
        window.setProperty("selectedGuid", BlueGuid);
        window.setProperty("page", 1);
        auto *items = window.findChild<BrowserModel *>(u"libraryItems"_s);
        return items && waitLoaded(items) ? items : nullptr;
    }

    // Every view of one content type, and one opened group of each view.
    void sweepLibraryType(App &app, Sweep &sweep, const QString &type) {
        auto *items = openLibrary(app);
        QVERIFY(items);
        // Every content type has its own test functions below.
        QStringList types;
        for (const auto &value : items->contentTypes())
            types.append(value.toMap().value(u"id"_s).toString());
        QCOMPARE(types, QStringList({u"music"_s, u"music-videos"_s}));
        items->selectContentType(type);
        QVERIFY(waitLoaded(items));
        for (const auto &viewValue : items->viewChoices()) {
            const auto view = viewValue.toMap().value(u"id"_s).toString();
            items->selectViewChoice(view);
            QVERIFY(waitLoaded(items));
            const auto screen = u"Library %1/%2"_s.arg(type, view);
            sweepScreen(app, sweep, screen);
            sweepGroup(app, sweep, items, screen);
        }
    }

    // A scope on the long folder, and a revealed row with its actions.
    void sweepScopedLibrary(App &app, Sweep &sweep) {
        auto *items = openLibrary(app);
        QVERIFY(items);
        items->selectContentType(u"music"_s);
        items->selectViewChoice(u"songs"_s);
        QVERIFY(waitLoaded(items));
        for (const auto &choice : items->folderChoices()) {
            const auto id = choice.toMap().value(u"id"_s).toString();
            if (id.contains(u"シティポップ"_s))
                items->selectFolder(id);
        }
        QVERIFY(waitLoaded(items));
        sweepScreen(app, sweep, u"Library scoped to the long folder"_s);
        sweepRevealedRow(app, sweep, u"Library revealed row"_s);
        // The revealed path is relative to its library folder; the full path is its name.
        QList<QQuickItem *> paths;
        walk(app.window->contentItem(), [&](QQuickItem *item) {
            if (item->objectName() == u"libraryRowPath"_s && shown(item, *app.window))
                paths.append(item);
        });
        QVERIFY(!paths.isEmpty());
        QVERIFY2(
            paths.first()->property("text").toString().startsWith(u"東京の夜 シティポップ選集/"_s),
            qPrintable(paths.first()->property("text").toString()));
        QVERIFY(middleElidedPathWithFullPath(paths.first()));
        sweepDialogs(app, sweep, items, u"Library"_s);
        items->selectFolder({});
        QVERIFY(waitLoaded(items));
    }

    void sweepFiles(App &app, Sweep &sweep) {
        auto *items = openLibrary(app);
        QVERIFY(items);
        // The files view shows every type, whichever is selected.
        items->selectContentType(u"music-videos"_s);
        QVERIFY(waitLoaded(items));
        auto fixture = iput::test::filesViewFixture();
        fixture[iput::test::FilesDecade].append(iput::test::filesLeaf(
            u"Очень длинное имя концертной записи - 真夜中のドア Stay With Me (2021 Remaster).flac"_s,
            u"Машина времени и симфонический оркестр Мариинского театра"_s, 412, 9800000,
            u"song"_s));
        fixture[iput::test::FilesDecade].append(
            iput::test::filesLeaf(u"a.mp3"_s, u"Artist"_s, 120, 1200000, u"song"_s));
        app.daemon.setFilesFixture(fixture);
        items->selectFolder({});
        items->selectViewChoice(u"files"_s);
        items->reload();
        QTRY_VERIFY(items->loaded() && items->rowCount() == 7);
        sweepScreen(app, sweep, u"Library files > roots"_s);
        items->act(BrowserModel::Open, 2, iput::test::FilesRoot);
        QTRY_VERIFY(items->loaded() && items->rowCount() == 2);
        items->act(BrowserModel::Open, 0, iput::test::FilesDecade);
        QTRY_VERIFY(items->loaded() && items->rowCount() == 9);
        sweepScreen(app, sweep, u"Library files > mixed"_s);
        const auto rows = itemsOfType(app.window->contentItem(), "FileSystemRow");
        QVERIFY(!rows.isEmpty());
        checkFilesPathAllocation(app, sweep.minimum, u"10 - Город золотой.flac"_s, false);
        if (QTest::currentTestFailed())
            return;
        checkFilesPathAllocation(app, sweep.minimum, u"a.mp3"_s, true);
        if (QTest::currentTestFailed())
            return;
        rows.first()->forceActiveFocus(Qt::TabFocusReason);
        sweepScreen(app, sweep, u"Library files > folder actions"_s);
        items->act(BrowserModel::Trash, 0, iput::test::FilesDecade + u"/Аквариум"_s);
        QTRY_VERIFY(!items->trashPath().isEmpty());
        sweepScreen(app, sweep, u"Library files > folder Delete"_s);
        items->cancelTrash();
        items->act(BrowserModel::Open, 2, iput::test::FilesDecade + u"/Новые записи"_s);
        QTRY_VERIFY(items->loaded() && items->empty());
        sweepScreen(app, sweep, u"Library files > empty directory"_s);
        app.daemon.setFilesFixture({});
        items->navigateTo(0);
        items->reload();
        QVERIFY(waitLoaded(items));
    }

    void checkFilesPathAllocation(App &app, bool minimum, const QString &fileName,
                                  bool completeAtWide) {
        QQuickItem *file = nullptr;
        walk(app.window->contentItem(), [&](QQuickItem *item) {
            if (item->objectName() == u"fileSystemName"_s &&
                item->property("text").toString() == fileName) {
                file = item;
                while (file &&
                       !QByteArray(file->metaObject()->className()).startsWith("FileSystemRow"))
                    file = file->parentItem();
            }
        });
        QVERIFY(file);
        file->forceActiveFocus(Qt::TabFocusReason);
        QQuickItem *path = nullptr, *plays = nullptr;
        walk(file, [&](QQuickItem *item) {
            if (item->objectName() == u"libraryRowPath"_s)
                path = item;
            if (item->objectName() == u"playsLane"_s)
                plays = item;
        });
        QTRY_VERIFY(path && plays && path->isVisible() && path->width() > 0);
        QVERIFY(QQuickTest::qWaitForPolish(app.window.get()));
        // Text.boundingRect() is the painted glyphs, not the layout allocation.
        const auto right =
            path->mapRectToScene(QRectF(0, 0, path->width(), path->height())).right();
        const auto trailing = plays->mapToScene(QPointF()).x();
        // The complete relative string keeps all space from its left neighbor to the
        // first trailing lane, not an arbitrary pixel or character allowance.
        QVERIFY2(qAbs(right - trailing) <= 1,
                 qPrintable(
                     u"minimum=%1 path x=%2 width=%3 natural=%4 right=%5 trailing=%6"_s.arg(minimum)
                         .arg(path->mapToScene(QPointF()).x())
                         .arg(path->width())
                         .arg(path->implicitWidth())
                         .arg(right)
                         .arg(trailing)));
        const bool fits = path->implicitWidth() <= path->width();
        // Keep both branches exercised at 1280 px, not just whichever one happens
        // to match a single path's current font metrics.
        if (!minimum)
            QCOMPARE(fits, completeAtWide);
        if (fits) {
            QVERIFY(!path->property("truncated").toBool());
        } else {
            QVERIFY(path->property("truncated").toBool());
            QVERIFY(middleElidedPathWithFullPath(path));
            QVERIFY(qAbs(path->width() - (trailing - path->mapToScene(QPointF()).x())) <= 1);
        }
        const auto absolute = iput::test::FilesDecade + u'/' + fileName;
        QCOMPARE(path->property("absolutePath").toString(), absolute);
        QCOMPARE(QQmlProperty::read(path, u"Accessible.name"_s, qmlContext(path)).toString(),
                 absolute);
        bool tooltipFound = false;
        for (auto *child : path->findChildren<QObject *>()) {
            if (child->inherits("QQuickToolTip")) {
                QCOMPARE(child->property("text").toString(), absolute);
                tooltipFound = true;
            }
        }
        QVERIFY(tooltipFound);
    }

    void sweepGroup(App &app, Sweep &sweep, BrowserModel *items, const QString &screen) {
        const auto &rows = items->browser().rows();
        qsizetype pick = -1;
        for (qsizetype i = 0; i < rows.size(); ++i) {
            const auto &row = rows.at(i);
            if (row.kind == u"song"_s || row.kind == u"music-video"_s || row.kind == u"track"_s)
                continue;
            if (pick < 0 || row.title.size() > rows.at(pick).title.size())
                pick = i;
        }
        if (pick < 0)
            return;
        const auto view = items->view();
        items->act(BrowserModel::Open, int(pick), rows.at(pick).id);
        if (!QTest::qWaitFor([&] { return items->canBack() && items->loaded(); }, 3000))
            return;
        sweepScreen(app, sweep, screen + u" > group"_s);
        items->back();
        QTest::qWaitFor([&] { return items->view() == view && items->loaded(); }, 3000);
    }

    void sweepRevealedRow(App &app, Sweep &sweep, const QString &screen) {
        auto &window = *app.window;
        const auto rows = itemsOfType(window.contentItem(), "ItemRow");
        QQuickItem *row = nullptr;
        for (auto *candidate : rows) {
            if (shown(candidate, window) && (!row || candidate->y() < row->y()))
                row = candidate;
        }
        if (!row)
            return;
        row->forceActiveFocus(Qt::TabFocusReason);
        QTest::qWait(300);
        sweep.screen = screen;
        sweep.check();
    }

    void sweepDialogs(App &app, Sweep &sweep, BrowserModel *items, const QString &screen) {
        const auto &rows = items->browser().rows();
        qsizetype pick = -1;
        for (qsizetype i = 0; i < rows.size(); ++i) {
            if (rows.at(i).canEdit &&
                (pick < 0 || rows.at(i).title.size() > rows.at(pick).title.size()))
                pick = i;
        }
        if (pick < 0)
            return;
        const auto id = rows.at(pick).id;
        items->act(BrowserModel::Edit, int(pick), id);
        if (QTest::qWaitFor([&] { return items->editDraft()->active(); }, 3000)) {
            QTest::qWait(300);
            sweep.screen = screen + u" > Edit dialog"_s;
            sweep.check();
            items->editDraft()->cancel();
            QTest::qWaitFor([&] { return !items->editDraft()->active(); }, 3000);
        }
        if (items->library() && rows.at(pick).canTrash) {
            items->act(BrowserModel::Trash, int(pick), id);
            if (QTest::qWaitFor([&] { return !items->trashPath().isEmpty(); }, 3000)) {
                QTest::qWait(300);
                sweep.screen = screen + u" > Delete dialog"_s;
                sweep.check();
                items->cancelTrash();
                QTest::qWaitFor([&] { return items->trashPath().isEmpty(); }, 3000);
            }
        }
        QTest::qWait(300);
    }

    BrowserModel *stagingModel(QQuickWindow &window) {
        for (auto *model : window.findChildren<BrowserModel *>()) {
            if (!model->library())
                return model;
        }
        return nullptr;
    }

    void sweepDevice(App &app, Sweep &sweep, const QString &state) {
        auto &window = *app.window;
        window.setProperty("page", 0);
        window.setProperty("selectedGuid", BlueGuid);
        auto *staging = stagingModel(window);
        QVERIFY(staging);
        QVERIFY(waitLoaded(staging));
        for (const auto &tab : ChoiceCatalog().mediaTabs()) {
            const auto id = tab.toMap().value(u"key"_s).toString();
            staging->selectTab(id);
            QVERIFY(waitLoaded(staging));
            const auto screen = u"Device %1, staging %2"_s.arg(state, id);
            sweepScreen(app, sweep, screen);
            sweepGroup(app, sweep, staging, screen);
        }
        staging->selectTab(u"songs"_s);
        QVERIFY(waitLoaded(staging));
        sweepRevealedRow(app, sweep, u"Device %1, revealed row"_s.arg(state));
        sweepDialogs(app, sweep, staging, u"Device %1"_s.arg(state));
        const auto &rows = staging->browser().rows();
        for (qsizetype i = 0; i < rows.size(); ++i) {
            if (!rows.at(i).save)
                continue;
            staging->act(BrowserModel::Save, int(i), rows.at(i).id);
            auto *draft = staging->saveDraft();
            if (QTest::qWaitFor([draft] { return draft->active(); }, 3000)) {
                QTest::qWait(300);
                sweep.screen = u"Device %1 > Save dialog"_s.arg(state);
                sweep.check();
                draft->cancel();
                QTest::qWaitFor([draft] { return !draft->active(); }, 3000);
            }
            break;
        }
    }

    void sweepSettings(App &app, Sweep &sweep) {
        auto &window = *app.window;
        window.setProperty("page", 2);
        auto *panel = window.findChild<SettingsPanel *>();
        QVERIFY(panel);
        panel->selectDevice(nullptr);
        sweepScreen(app, sweep, u"Settings > Library folders"_s);
        for (const auto &guid : {BlueGuid, TestGuid}) {
            auto *device = app.session.selectedDevice(guid);
            if (!device || !device->ready())
                continue;
            panel->selectDevice(device);
            QTest::qWaitFor([device] { return device->settingsReady(); }, 3000);
            const auto screen = u"Settings > %1"_s.arg(device->name());
            sweepScreen(app, sweep, screen);
            for (auto *more : {buttonWithText(window.contentItem(), u"More colors..."_s)}) {
                if (!more || !more->isEnabled())
                    continue;
                click(window, more);
                QTest::qWait(300);
                m_openedMenus.insert(u"color palette"_s);
                sweep.screen = screen + u" > color palette"_s;
                sweep.popupsOnly = true;
                sweep.check();
                sweep.popupsOnly = false;
                QTest::keyClick(&window, Qt::Key_Escape);
                QTest::qWait(200);
            }
        }
        panel->selectDevice(nullptr);
    }

    void sweepWizard(App &app, Sweep &sweep) {
        auto &window = *app.window;
        window.setProperty("page", 0);
        auto *wizard = window.findChild<SetupWizard *>();
        QTRY_VERIFY(wizard = window.findChild<SetupWizard *>());
        for (int step = 0; step < 3; ++step) {
            wizard->selectTab(step);
            if (wizard->step() != step)
                wizard->advance();
            QTRY_COMPARE(wizard->step(), step);
            QTest::qWait(300);
            sweepScreen(app, sweep, u"Wizard step %1"_s.arg(step + 1));
        }
        // Step 3 sums up the setup, colors by name. The fixture iPod has the default colors.
        QCOMPARE(summaryValue(window, u"Device color"_s), u"iPut Sky"_s);
        QCOMPARE(summaryValue(window, u"Click wheel color"_s), u"iPut White"_s);
    }

    // The value beside a label in the wizard's summary, or "" when the row is missing.
    static QString summaryValue(QQuickWindow &window, const QString &label) {
        QString value;
        walk(window.contentItem(), [&](QQuickItem *item) {
            if (!value.isEmpty() || !item->inherits("QQuickText") ||
                item->property("text").toString() != label || !item->parentItem())
                return;
            for (auto *sibling : item->parentItem()->childItems()) {
                if (sibling != item && sibling->inherits("QQuickText"))
                    value = sibling->property("text").toString();
            }
        });
        return value;
    }

    // Sweeps the screens at the default window size and at the minimum. Slow sweeps have a
    // test function for each size, so that they can run side by side.
    void run(const QString &state, std::function<void(App &, Sweep &)> screens,
             const QList<bool> &minimumSizes = {false, true}) {
        m_openedMenus.clear();
        App app(state);
        QVERIFY(app.start(state));
        app.load();
        QVERIFY(!QTest::currentTestFailed());
        const auto *theme = app.engine.singletonInstance<QObject *>(u"IPut.App"_s, u"Theme"_s);
        QVERIFY(theme);
        Sweep sweep(*app.window, *theme);
        for (const bool minimum : minimumSizes) {
            sweep.minimum = minimum;
            app.window->resize(minimum ? theme->property("minimumWidth").toInt()
                                       : theme->property("windowWidth").toInt(),
                               minimum ? theme->property("minimumHeight").toInt()
                                       : theme->property("windowHeight").toInt());
            QTest::qWait(200);
            screens(app, sweep);
            if (QTest::currentTestFailed())
                return;
        }
        report(sweep.findings);
    }

    static QString summary(const Finding &finding) {
        constexpr qsizetype shownMessages = 4;
        auto lines = finding.messages.mid(0, shownMessages);
        if (finding.messages.size() > shownMessages)
            lines.append(u"... and %1 more"_s.arg(finding.messages.size() - shownMessages));
        return lines.join(u"\n    "_s);
    }

    void runLibraryType(const QString &type, bool minimum) {
        const auto screens = [&](App &app, Sweep &sweep) { sweepLibraryType(app, sweep, type); };
        run(u"idle"_s, screens, {minimum});
        verifyLibraryMenusOpened();
    }

    void runLibraryFiles(bool minimum) {
        run(u"idle"_s, [this](App &app, Sweep &sweep) { sweepFiles(app, sweep); }, {minimum});
        verifyLibraryMenusOpened();
    }

    void verifyLibraryMenusOpened() {
        verifyOpened({u"libraryScopeMenu"_s, u"libraryViewMenu"_s, u"libraryDeviceMenu"_s,
                      u"libraryAddFolderMenu"_s});
    }

    // Every menu of the screens was opened at least once.
    void verifyOpened(const QStringList &menus) {
        for (const auto &menu : menus)
            QVERIFY2(m_openedMenus.contains(menu), qPrintable(menu));
    }

    void report(const std::map<QString, Finding> &findings) {
        const auto test = QByteArray(QTest::currentTestFunction());
        std::set<QString> expected;
        for (const auto &entry : known) {
            if (test != entry.test)
                continue;
            const auto key = QString::fromUtf8(entry.key);
            expected.insert(key);
            const auto found = findings.find(key);
            const auto detail = found == findings.end() ? u"not found"_s : summary(found->second);
            qInfo().noquote() << u"KNOWN %1 [%2]\n    %3"_s.arg(key, QString::fromUtf8(entry.owner),
                                                                detail);
            QEXPECT_FAIL("", qPrintable(u"%1: %2"_s.arg(QString::fromUtf8(entry.owner), key)),
                         Continue);
            QVERIFY2(found == findings.end(), qPrintable(key));
        }
        QStringList unexpected;
        for (const auto &[key, finding] : findings) {
            if (expected.contains(key))
                continue;
            qInfo().noquote() << u"NEW %1\n    %2"_s.arg(key, summary(finding));
            unexpected.append(key);
        }
        QVERIFY2(unexpected.isEmpty(), qPrintable(unexpected.join(u"; "_s)));
    }

private slots:
    void ignoreUrl(const QUrl &) {}

    void longNameShowsBeginning() {
        App app(u"idle"_s);
        QVERIFY(app.start(u"idle"_s));
        app.forceColorScheme(false);
        QVERIFY(!QTest::currentTestFailed());
        app.load();
        QVERIFY(!QTest::currentTestFailed());
        auto &window = *app.window;
        window.resize(1280, 800);
        window.setProperty("page", 2);
        auto *panel = window.findChild<SettingsPanel *>();
        auto *device = app.session.selectedDevice(BlueGuid);
        QVERIFY(panel && device);
        panel->selectDevice(device);
        QTRY_VERIFY(device->settingsReady());
        auto *field = window.findChild<QQuickItem *>(u"settingsNameField"_s);
        QVERIFY(field);
        QVERIFY(QQuickTest::qWaitForPolish(&window));
        QVERIFY(!field->hasActiveFocus());
        QTRY_COMPARE(field->property("text").toString(), BlueName);
        QVERIFY(field->property("contentWidth").toReal() > field->width());
        QTRY_VERIFY(textPositionVisible(field, 0));

        FakeDevice *fake = nullptr;
        for (auto *candidate : app.daemon.findChildren<FakeDevice *>())
            if (candidate->property("Guid") == BlueGuid)
                fake = candidate;
        QVERIFY(fake);
        const auto changedName = BlueName + u" - a long name from the service"_s;
        QString revision;
        fake->GetSettings(revision);
        QVERIFY(!fake->UpdateSettings(revision, u"{\"name\":\"%1\"}"_s.arg(changedName)).isEmpty());
        QTRY_COMPARE(field->property("text").toString(), changedName);
        QVERIFY(!field->hasActiveFocus());
        QTRY_VERIFY(textPositionVisible(field, 0));

        field->forceActiveFocus();
        QTest::keyClick(&window, Qt::Key_End);
        QTest::keyClick(&window, Qt::Key_X);
        const auto editedName = changedName + u"x"_s;
        QTRY_COMPARE(field->property("text").toString(), editedName);
        QCOMPARE(field->property("cursorPosition").toInt(), editedName.size());
        QTRY_VERIFY(textPositionVisible(field, editedName.size()));
        QVERIFY(textPosition(field, 0).left() < 0);
        QTest::keyClick(&window, Qt::Key_Left, Qt::ShiftModifier);
        QCOMPARE(field->property("selectedText").toString(), u"x"_s);
        QCOMPARE(field->property("cursorPosition").toInt(), editedName.size() - 1);
        QVERIFY(textPositionVisible(field, editedName.size()));
        QTest::keyClick(&window, Qt::Key_Tab);
        QTRY_VERIFY(!field->hasActiveFocus());
        QTRY_VERIFY(textPositionVisible(field, 0));
        QTRY_COMPARE(device->name(), editedName);
        QTRY_VERIFY(!device->hasPendingSettings());

        field->forceActiveFocus();
        QTest::keyClick(&window, Qt::Key_End);
        QTest::keyClick(&window, Qt::Key_Y);
        QTRY_COMPARE(field->property("text").toString(), editedName + u"y"_s);
        QTest::keyClick(&window, Qt::Key_Escape);
        QTRY_COMPARE(field->property("text").toString(), editedName);
        QTest::keyClick(&window, Qt::Key_Tab);
        QTRY_VERIFY(!field->hasActiveFocus());
        QTRY_VERIFY(textPositionVisible(field, 0));
        QCOMPARE(device->name(), editedName);

        const auto directory = qEnvironmentVariable("IPUT_NAME_CAPTURE_DIR");
        if (!directory.isEmpty()) {
            QVERIFY(QQuickTest::qWaitForPolish(&window));
            QVERIFY(QDir().mkpath(directory));
            const auto image = window.grabWindow();
            QCOMPARE(image.size(), QSize(1280, 800));
            QVERIFY(image.save(QDir(directory).filePath(u"long-name-1280x800-light.png"_s)));
        }
    }

    void ipodNameSettings_data() {
        QTest::addColumn<QSize>("size");
        QTest::addColumn<bool>("dark");
        for (const auto size : {QSize(1280, 800), QSize(1100, 600)})
            for (const bool dark : {false, true})
                QTest::newRow(qPrintable(u"%1x%2-%3"_s.arg(size.width())
                                             .arg(size.height())
                                             .arg(dark ? u"dark"_s : u"light"_s)))
                    << size << dark;
    }

    void renamePublishesBeforeFinishing() {
        App app(u"idle"_s);
        QVERIFY(app.start(u"idle"_s));
        FakeDevice *fake = nullptr;
        for (auto *candidate : app.daemon.findChildren<FakeDevice *>())
            if (candidate->property("Guid") == BlueGuid)
                fake = candidate;
        QVERIFY(fake);
        RenamePublicationObserver observed;
        auto client = QDBusConnection::sessionBus();
        QVERIFY(client.connect(app.bus.baseService(), fake->path().path(),
                               u"org.freedesktop.DBus.Properties"_s, u"PropertiesChanged"_s,
                               &observed,
                               SLOT(propertiesChanged(QString, QVariantMap, QStringList))));
        fake->holdRename(true);
        const auto job = fake->RenameIpod(u"New iPod"_s);
        QVERIFY(job != iput::daemon::noObject());
        QVERIFY(client.connect(app.bus.baseService(), job.path(),
                               QString::fromLatin1(iput::dbus::JobInterface), u"Finished"_s,
                               &observed, SLOT(finished(QString, QString, QString))));
        fake->holdRename(false);
        // A subsequent action must not coalesce away the name belonging to the finished job.
        fake->setIpodName({});
        QTRY_VERIFY(observed.events.contains(u"finished"_s));
        const auto name = observed.events.indexOf(u"name:New iPod"_s);
        QVERIFY2(name >= 0, qPrintable(observed.events.join(u", "_s)));
        QVERIFY(name < observed.events.indexOf(u"finished"_s));
    }

    void ipodNameSettings() {
        QFETCH(QSize, size);
        QFETCH(bool, dark);
        QGuiApplication::styleHints()->setColorScheme(dark ? Qt::ColorScheme::Dark
                                                           : Qt::ColorScheme::Light);
        const auto restoreScheme =
            qScopeGuard([] { QGuiApplication::styleHints()->unsetColorScheme(); });
        App app(u"idle"_s);
        QVERIFY(app.start(u"idle"_s));
        app.forceColorScheme(dark);
        QVERIFY(!QTest::currentTestFailed());
        FakeDevice *fake = nullptr;
        for (auto *candidate : app.daemon.findChildren<FakeDevice *>())
            if (candidate->property("Guid") == BlueGuid)
                fake = candidate;
        QVERIFY(fake);
        QString revision;
        fake->GetSettings(revision);
        QVERIFY(!fake->UpdateSettings(revision, uR"({"name":"Blue iPod"})"_s).isEmpty());
        fake->setIpodName(u"Blue iPod"_s);
        app.load();
        auto &window = *app.window;
        auto *theme = app.engine.singletonInstance<QObject *>(u"IPut.App"_s, u"Theme"_s);
        QVERIFY(theme);
        QCOMPARE(theme->property("dark").toBool(), dark);
        QCOMPARE(theme->property("page").value<QColor>(),
                 QColor(dark ? u"#14161C"_s : u"#F7F8FA"_s));
        window.resize(size);
        window.setProperty("page", 2);
        auto *panel = window.findChild<SettingsPanel *>();
        QVERIFY(panel);
        auto *device = app.session.selectedDevice(BlueGuid);
        QVERIFY(device);
        panel->selectDevice(device);
        QTRY_VERIFY(device->settingsReady());
        auto *field = window.findChild<QQuickItem *>(u"settingsNameField"_s);
        auto *button = window.findChild<QQuickItem *>(u"renameIpodButton"_s);
        auto *comparison = window.findChild<QQuickItem *>(u"ipodNameComparison"_s);
        QVERIFY(field && button && comparison);
        const auto capture = [&](const QString &frame) {
            const auto directory = qEnvironmentVariable("IPUT_NAME_CAPTURE_DIR");
            if (directory.isEmpty())
                return;
            QVERIFY(QQuickTest::qWaitForPolish(&window));
            QVERIFY(QDir().mkpath(directory));
            QTest::qWait(250);
            const auto name = u"%1-%2x%3-%4.png"_s.arg(frame)
                                  .arg(size.width())
                                  .arg(size.height())
                                  .arg(dark ? u"dark"_s : u"light"_s);
            const auto image = window.grabWindow();
            QCOMPARE(image.size(), size);
            QVERIFY(image.save(QDir(directory).filePath(name)));
        };
        QTRY_VERIFY(!comparison->isVisible());
        QVERIFY(!button->isVisible());
        QTest::mouseMove(&window, QPoint(5, 5));
        capture(u"frame-3-matching"_s);
        fake->setIpodName(u"Alex's iPod"_s);
        QTRY_VERIFY(comparison->isVisible());
        QVERIFY(button->isVisible());
        QCOMPARE(button->property("text").toString(), u"Rename the iPod to \"Blue iPod\""_s);
        capture(u"frame-1-different"_s);
        if (size.width() == 1100)
            capture(u"frame-6-minimum"_s);
        if (dark)
            capture(u"frame-7-dark"_s);
        const auto center = button->mapRectToScene(button->boundingRect()).center().x();
        int palettes = 0;
        walk(window.contentItem(), [&](QQuickItem *item) {
            if (item->objectName() != u"settingsPaletteButton"_s)
                return;
            ++palettes;
            const auto paletteCenter = item->mapRectToScene(item->boundingRect()).center().x();
            QVERIFY2(qAbs(paletteCenter - center) < 0.5,
                     qPrintable(
                         u"palette center %1, rename center %2"_s.arg(paletteCenter).arg(center)));
        });
        QCOMPARE(palettes, 2);
        QVERIFY(QRectF(QPointF(), window.size())
                    .contains(button->mapRectToScene(button->boundingRect())));
        QTest::mouseMove(&window, QPoint(5, 5));
        QTest::mouseMove(&window, button->mapToScene(button->boundingRect().center()).toPoint());
        auto *timer = button->findChild<QObject *>(u"toolTipStillness"_s);
        auto *tip = button->findChild<QObject *>(u"appToolTip"_s);
        QVERIFY(timer && tip);
        QVERIFY(QMetaObject::invokeMethod(timer, "triggered"));
        QTRY_VERIFY(tip->property("visible").toBool());
        QVERIFY(tip->property("x").toReal() >= button->width());
        QVERIFY(qAbs(tip->property("y").toReal() + tip->property("height").toReal() / 2 -
                     button->height() / 2) < 0.5);
        capture(u"frame-2-pencil-tooltip"_s);
        field->forceActiveFocus();
        QTest::keyClick(&window, Qt::Key_A, Qt::ControlModifier);
        for (const char key : QByteArray("New iPod"))
            QTest::keyClick(&window, key);
        QTRY_COMPARE(button->property("text").toString(), u"Rename the iPod to \"New iPod\""_s);
        QCOMPARE(fake->property("IpodName").toString(), u"Alex's iPod"_s);
        fake->holdRename(true);
        click(window, button);
        QTRY_VERIFY(device->renamingIpod());
        QTRY_VERIFY(!device->hasPendingSettings());
        QTRY_COMPARE(fake->renameRequests.size(), 1);
        QCOMPARE(fake->renameRequests.first(), u"New iPod"_s);
        QCOMPARE(fake->property("Name").toString(), u"New iPod"_s); // Saved before the method.
        QTRY_VERIFY(button->property("busy").toBool());
        click(window, button);
        QCOMPARE(fake->renameRequests.size(), 1); // Ignore another click while busy.
        capture(u"name-busy"_s);
        fake->holdRename(false);
        QTRY_VERIFY(!device->renamingIpod());
        QCOMPARE(fake->renameRequests.size(), 1);
        QTRY_VERIFY(!comparison->isVisible());
        fake->setIpodName(u"Alex's iPod"_s);
        QTRY_COMPARE(device->ipodName(), u"Alex's iPod"_s);
        QCOMPARE(panel->nameText(), u"New iPod"_s);
        QTRY_VERIFY(comparison->isVisible());
        fake->renameFailure = u"Could not rename the iPod."_s;
        click(window, button);
        QTRY_COMPARE(fake->renameRequests.size(), 2);
        QTRY_VERIFY(!device->renamingIpod());
        QCOMPARE(fake->renameRequests.size(), 2);
        QTRY_VERIFY(app.session.notices()->current().value("text").toString().contains(
            u"Could not rename"));
        QVERIFY(!device->ipodName().isEmpty());
        capture(u"name-failed"_s);
        fake->settingsWriteFailure = u"Could not save the name."_s;
        panel->editName(u"Unsaved iPod"_s);
        panel->renameIpod();
        QVERIFY(device->renamingIpod());
        QTRY_VERIFY(!device->renamingIpod());
        QVERIFY(!device->hasPendingSettings());
        QVERIFY(!device->settingsError().isEmpty());
        QCOMPARE(fake->renameRequests.size(), 2);
        QCOMPARE(fake->property("IpodName").toString(), u"Alex's iPod"_s);
        fake->settingsWriteFailure.clear();
        panel->editName(u"Blue iPod"_s);
        panel->commitName();
        QTRY_COMPARE(device->name(), u"Blue iPod"_s);
        QTRY_VERIFY(!device->hasPendingSettings());
        QVERIFY(device->settingsError().isEmpty());
        while (app.session.notices()->count())
            app.session.notices()->dismiss(
                app.session.notices()->current().value("noticeId").toULongLong());
        fake->setIpodName(u"Alex's iPod with a very long name that needs more than one line"_s);
        QTRY_VERIFY(device->ipodName().contains(u"very long"));
        QVERIFY(QQuickTest::qWaitForPolish(&window));
        auto *value = window.findChild<QQuickItem *>(u"ipodNameValue"_s);
        QVERIFY(value);
        QCOMPARE(value->property("font").value<QFont>().pixelSize(), 14);
        QVERIFY(!value->property("truncated").toBool());
        QVERIFY(value->property("contentHeight").toReal() <= value->height() + 1);
        QCOMPARE(button->mapRectToScene(button->boundingRect()).center().x(), center);
        capture(u"name-long"_s);
        fake->setIpodName(u"Alex's iPod"_s);
        QTRY_COMPARE(device->ipodName(), u"Alex's iPod"_s);
        fake->setNoticeState(u"disconnected"_s, {});
        fake->setIpodName(device->ipodName(), false);
        QTRY_VERIFY(!button->isEnabled());
        QVERIFY(comparison->isVisible());
        QTest::mouseMove(&window, QPoint(5, 5));
        capture(u"frame-4b-disconnected"_s);
        fake->setIpodName({});
        QTRY_VERIFY(!comparison->isVisible()); // An old service has no name reading.
    }

    void ipodClockSettings_data() { ipodNameSettings_data(); }

    void ipodClockSettings() {
        QFETCH(QSize, size);
        QFETCH(bool, dark);
        App app(u"idle"_s);
        QVERIFY(app.start(u"idle"_s));
        app.forceColorScheme(dark);
        FakeDevice *fake = nullptr;
        for (auto *candidate : app.daemon.findChildren<FakeDevice *>())
            if (candidate->property("Guid") == BlueGuid)
                fake = candidate;
        QVERIFY(fake);
        QString revision;
        fake->GetSettings(revision);
        QVERIFY(!fake->UpdateSettings(revision, uR"({"name":"Blue iPod"})"_s).isEmpty());
        fake->setIpodName(u"Alex's iPod"_s);
        fake->setClockReading(u"different"_s, u"Last seen:\nJan 30, 2000, 02:07"_s);
        app.load();
        app.session.notices()->setSchedule([](int, std::function<void()>) {});
        auto &window = *app.window;
        window.resize(size);
        window.setProperty("page", 2);
        auto *panel = window.findChild<SettingsPanel *>();
        auto *device = app.session.selectedDevice(BlueGuid);
        QVERIFY(panel && device);
        panel->selectDevice(device);
        QTRY_VERIFY(device->settingsReady());
        auto *button = window.findChild<QQuickItem *>(u"setClockButton"_s);
        auto *record = window.findChild<QQuickItem *>(u"clockSeenText"_s);
        auto *status = window.findChild<QQuickItem *>(u"clockStatusText"_s);
        QVERIFY(button && record && status);
        QTRY_VERIFY(button->isVisible());
        QCOMPARE(status->property("text").toString(), u"Different from this computer's time"_s);
        QCOMPARE(record->property("text").toString(), u"Last seen:\nJan 30, 2000, 02:07"_s);
        QVERIFY(QQuickTest::qWaitForPolish(&window));
        QCOMPARE(record->property("lineCount").toInt(), 2);
        QCOMPARE(record->property("font").value<QFont>().pixelSize(), 14);
        auto *notices = app.session.notices();
        QTRY_COMPARE(notices->count(), 1);
        QCOMPARE(notices->current().value("icon").toString(), u"clock"_s);
        QCOMPARE(notices->current().value("actionText").toString(),
                 u"Set to this computer's time"_s);
        notices->dismiss(notices->current().value("noticeId").toULongLong());
        const auto capture = [&](const QString &frame) {
            const auto directory = qEnvironmentVariable("IPUT_CLOCK_CAPTURE_DIR");
            if (directory.isEmpty())
                return;
            QVERIFY(QQuickTest::qWaitForPolish(&window));
            QVERIFY(QDir().mkpath(directory));
            QTest::qWait(250);
            const auto name = u"%1-%2x%3-%4.png"_s.arg(frame)
                                  .arg(size.width())
                                  .arg(size.height())
                                  .arg(dark ? u"dark"_s : u"light"_s);
            QVERIFY(window.grabWindow().save(QDir(directory).filePath(name)));
        };
        QTest::mouseMove(&window, QPoint(5, 5));
        capture(u"frame-1-different"_s);
        QTest::mouseMove(&window, button->mapToScene(button->boundingRect().center()).toPoint());
        auto *timer = button->findChild<QObject *>(u"toolTipStillness"_s);
        auto *tip = button->findChild<QObject *>(u"appToolTip"_s);
        QVERIFY(timer && tip);
        QVERIFY(QMetaObject::invokeMethod(timer, "triggered"));
        QTRY_VERIFY(tip->property("visible").toBool());
        QVERIFY(tip->property("x").toReal() >= button->width());
        capture(u"frame-1-clock-tooltip"_s);
        QTest::mouseMove(&window, QPoint(5, 5));
        const auto center = button->mapRectToScene(button->boundingRect()).center().x();
        int palettes = 0;
        walk(window.contentItem(), [&](QQuickItem *item) {
            if (item->objectName() == u"settingsPaletteButton"_s) {
                ++palettes;
                QVERIFY(qAbs(item->mapRectToScene(item->boundingRect()).center().x() - center) <
                        0.5);
            }
        });
        QCOMPARE(palettes, 2);
        QVERIFY(QRectF(QPointF(), window.size())
                    .contains(button->mapRectToScene(button->boundingRect())));
        QVERIFY(!status->property("truncated").toBool());
        fake->holdClock(true);
        click(window, button);
        QTRY_COMPARE(fake->clockRequests, 1);
        QTRY_VERIFY(device->settingClock());
        QVERIFY(button->property("busy").toBool());
        click(window, button);
        QCOMPARE(fake->clockRequests, 1);
        fake->holdClock(false);
        QTRY_COMPARE(device->clockState(), u"set"_s);
        QTRY_VERIFY(!device->settingClock());
        QCOMPARE(status->property("text").toString(), u"Set to this computer's time"_s);
        QVERIFY(!record->property("text").toString().startsWith(u"Last seen:"_s));
        QCOMPARE(notices->count(), 1); // The ordinary job feedback remains independent.
        QCOMPARE(notices->current().value("text").toString(), u"Set iPod clock finished."_s);
        QVERIFY(notices->current().value("action").toString().isEmpty());
        notices->dismiss(notices->current().value("noticeId").toULongLong());
        capture(u"frame-2-set"_s);
        fake->setClockReading(u"matches"_s, u"Last seen:\nDec 31, 03:14"_s);
        QTRY_COMPARE(status->property("text").toString(), u"Matches this computer's time"_s);
        capture(u"frame-3-matches"_s);
        fake->setClockReading(u"unknown"_s, {});
        QTRY_COMPARE(device->clockState(), u"unknown"_s);
        QVERIFY(!record->isVisible());
        QCOMPARE(status->property("text").toString(), u"Set it to this computer's time?"_s);
        QCOMPARE(button->mapRectToScene(button->boundingRect()).center().x(), center);
        capture(u"frame-4a-unknown"_s);
        fake->setClockReading(u"different"_s, u"Last seen:\nJan 30, 2000, 02:07"_s);
        QTRY_COMPARE(device->clockState(), u"different"_s);
        QCOMPARE(notices->count(), 0); // No second clock offer during this connection.
        fake->clockFailure = u"The iPod refused the clock command."_s;
        click(window, button);
        QTRY_COMPARE(fake->clockRequests, 2);
        QTRY_VERIFY(!device->settingClock());
        QTRY_VERIFY(notices->current().value("text").toString().contains(u"refused"_s));
        QCOMPARE(device->clockState(), u"different"_s);
        capture(u"clock-failure"_s);
        notices->dismiss(notices->current().value("noticeId").toULongLong());
        fake->setNoticeState(u"disconnected"_s, {});
        fake->setIpodName(u"Alex's iPod"_s, false);
        fake->setClockReading(u"different"_s, u"Last seen:\nJan 30, 2000, 02:07"_s);
        QTRY_VERIFY(!button->isEnabled());
        auto *rename = window.findChild<QQuickItem *>(u"renameIpodButton"_s);
        QVERIFY(rename);
        QTRY_VERIFY(!rename->isEnabled());
        QTRY_COMPARE(status->property("text").toString(), u"iPod not connected"_s);
        QCOMPARE(record->property("text").toString(), u"Last seen:\nJan 30, 2000, 02:07"_s);
        capture(u"frame-4b-disconnected"_s);
        fake->setNoticeState(u"ready"_s, {});
        fake->setIpodName(u"Alex's iPod"_s, true);
        fake->setClockReading(u"different"_s, u"Last seen:\nJan 30, 2000, 02:07"_s);
        QTRY_COMPARE(notices->count(), 1);
        window.setProperty("page", 0);
        capture(u"frame-5-notice"_s);
        fake->clockFailure.clear();
        const auto id = notices->current().value("noticeId").toULongLong();
        notices->requestAction(id);
        QTRY_COMPARE(fake->clockRequests, 3);
        QTRY_VERIFY(!device->settingClock());
        QTRY_COMPARE(device->clockState(), u"set"_s);
        QVERIFY(notices->current().value("action").toString() != u"set-clock"_s);
        window.setProperty("page", 2);
        fake->setClockReading({}, {});
        QTRY_VERIFY(!device->hasClock());
        QVERIFY(!button->isVisible()); // An older service has no comparison row.
    }

    void newIpodInfoToast() {
        App app(u"idle"_s);
        QVERIFY(app.start(u"idle"_s));
        app.load();
        QVERIFY(!QTest::currentTestFailed());
        app.session.notices()->setSchedule([](int, std::function<void()>) {});
        FakeDevice *device = nullptr;
        for (auto *candidate : app.daemon.findChildren<FakeDevice *>()) {
            if (candidate->property("Guid").toString() == BlueGuid)
                device = candidate;
        }
        QVERIFY(device);
        const auto text = u"New iPod: finish setup to prepare it"_s;
        device->setNoticeState(u"new"_s, text);
        auto *notices = app.session.notices();
        QTRY_COMPARE(notices->count(), 1);
        QCOMPARE(notices->current().value("severity").toInt(), int(IPut::Client::Notice::Info));
        QList<QQuickItem *> messages;
        QTRY_VERIFY(([&] {
            messages.clear();
            walk(app.window->contentItem(), [&](QQuickItem *item) {
                if (item->objectName() == u"noticeText"_s && shown(item, *app.window))
                    messages.append(item);
            });
            return messages.size() == 1;
        })());
        QCOMPARE(messages.first()->property("text").toString(), text);
        QCOMPARE(itemsOfType(app.window->contentItem(), "NoticeStrip").size(), 0);
        auto *area = app.window->findChild<QQuickItem *>(u"operationNotices"_s);
        QVERIFY(area && area->isVisible() && area->width() <= 520);
        QQuickItem *info = nullptr;
        walk(area, [&](QQuickItem *item) {
            if (item->property("source").toUrl().path().endsWith(u"i-info-circle.svg"_s))
                info = item;
        });
        QVERIFY(info);
        QCOMPARE(info->property("color").value<QColor>(), QColor(u"#79C6EE"_s));
    }

    void noticeArea() {
        run(u"idle"_s, [this](App &app, Sweep &sweep) {
            auto &window = *app.window;
            window.setProperty("page", 1);
            auto *browser = window.findChild<BrowserModel *>(u"libraryItems"_s);
            QVERIFY(browser);
            browser->selectViewChoice(u"songs"_s);
            QVERIFY(waitLoaded(browser));
            auto *notices = app.session.notices();
            notices->setWindowActive(true);
            QList<std::function<void()>> timers;
            notices->setSchedule([&](int, std::function<void()> done) { timers.append(done); });
            const auto cleanTimers =
                qScopeGuard([&] { notices->setSchedule([](int, std::function<void()>) {}); });
            const auto clear = [&] {
                while (notices->count())
                    notices->dismiss(notices->current().value("noticeId").toULongLong());
            };
            clear();
            QQuickItem *area = nullptr;
            walk(window.contentItem(), [&](QQuickItem *item) {
                if (item->objectName() == u"operationNotices"_s)
                    area = item;
            });
            // The empty area is hidden and skipped by walk.
            if (!area)
                area = window.findChild<QQuickItem *>(u"operationNotices"_s);
            QVERIFY(area);
            const auto capture = [&](const QString &name) {
                const auto directory = qEnvironmentVariable("IPUT_NOTICE_CAPTURE_DIR");
                if (directory.isEmpty() || sweep.minimum)
                    return;
                QVERIFY(QDir().mkpath(directory));
                QTest::qWait(250);
                const auto image = window.grabWindow();
                QCOMPARE(image.size(), QSize(1280, 800));
                QVERIFY(image.save(QDir(directory).filePath(name + u".png"_s)));
            };
            const auto shownNoticeTexts = [&] {
                QList<QQuickItem *> texts;
                walk(window.contentItem(), [&](QQuickItem *item) {
                    if (item->objectName() == u"noticeText"_s && shown(item, window))
                        texts.append(item);
                });
                return texts;
            };
            const auto noticeButton = [&](const QString &text) {
                return buttonWithText(window.contentItem(), text);
            };
            const auto checkSurface = [&] {
                QVERIFY(area->isVisible());
                QVERIFY(area->width() <= 520);
                const auto rect = area->mapRectToScene(area->boundingRect());
                QVERIFY(qAbs(rect.center().x() - (window.width() + 76) / 2.0) < 1);
                QCOMPARE(itemsOfType(window.contentItem(), "NoticeStrip").size(), 0);
                for (auto *text : shownNoticeTexts()) {
                    QVERIFY(!text->property("truncated").toBool());
                    QVERIFY(text->property("contentHeight").toReal() <= text->height() + 1);
                }
            };
            const IPut::Client::NoticeSource partial{u"Library scan"_s, {}, u"scan"_s};
            const auto owner = QString::number(window.width());
            notices->collect({u"/notice/partial"_s, u"done"_s, {}, u"7 files skipped"_s, 7},
                             partial, owner);
            QTRY_COMPARE(shownNoticeTexts().size(), 1);
            sweepScreen(app, sweep, u"Notices > partial"_s);
            checkSurface();
            capture(u"frame-2-skipped-files"_s);
            notices->collect({{}, u"done"_s, {}, u"12 songs added to Library"_s},
                             {u"Add"_s, {}, {}, true}, {});
            notices->collect(
                {{}, u"failed"_s, {}, u"Could not sync Blue iPod: not enough space on the iPod."_s},
                {u"Sync"_s}, {});
            QTRY_COMPARE(notices->count(), 3);
            QTRY_COMPARE(shownNoticeTexts().size(), 1);
            auto *count = noticeButton(u"Show all 3 notices"_s);
            QVERIFY(count);
            click(window, count);
            QTRY_VERIFY(notices->expanded());
            QTRY_COMPARE(shownNoticeTexts().size(), 3);
            sweepScreen(app, sweep, u"Notices > expanded mixed list"_s);
            checkSurface();
            QTest::keyClick(&window, Qt::Key_Escape);
            QTRY_VERIFY(!notices->expanded());
            QTRY_COMPARE(shownNoticeTexts().size(), 1);
            // Dismiss the error by its actual icon control. Other entries survive.
            auto *dismiss = noticeButton(notices->current().value("dismissText").toString());
            QVERIFY(dismiss);
            click(window, dismiss);
            QTRY_COMPARE(notices->count(), 2);
            clear();
            QTest::mouseMove(&window, QPoint(1, 1));
            browser->setCurrentRow(0);
            window.contentItem()->forceActiveFocus();
            notices->setInteracting(false);
            notices->collect({{}, u"done"_s, {}, u"12 songs added to Library"_s},
                             {u"Add"_s, {}, {}, true}, {});
            QTRY_COMPARE(shownNoticeTexts().size(), 1);
            sweepScreen(app, sweep, u"Notices > success"_s);
            QVERIFY(!timers.isEmpty());
            timers.last()();
            QTRY_COMPARE(notices->count(), 0);
            notices->collect({{}, u"failed"_s, {}, u"Could not sync Blue iPod"_s}, {u"Sync"_s}, {});
            const auto scheduled = timers.size();
            QCoreApplication::processEvents();
            QCOMPARE(timers.size(), scheduled);
            QTRY_COMPARE(shownNoticeTexts().size(), 1);
            sweepScreen(app, sweep, u"Notices > persistent error"_s);
            clear();
            // Real per-job filter from the snapshot, not a QML-side text match.
            const Rows problems{QVariantMap{{"job", "/notice/files"},
                                            {"code", "LibraryScanSkipped"},
                                            {"path", "/Music/skipped.flac"},
                                            {"reason", "Invalid file"}},
                                QVariantMap{{"job", "/other/job"},
                                            {"code", "LibraryScanSkipped"},
                                            {"path", "/Music/unrelated.flac"},
                                            {"reason", "Other job"}}};
            app.daemon.setLibraryProblems(problems);
            QTRY_COMPARE(app.connection.snapshot().root.value("LibraryProblems").toList().size(),
                         2);
            notices->collect({u"/notice/files"_s, u"done"_s, {}, u"1 file skipped"_s, 1}, partial,
                             owner);
            auto *show = noticeButton(u"Show 1 skipped file"_s);
            QTRY_VERIFY(show = noticeButton(u"Show 1 skipped file"_s));
            QCOMPARE(
                app.session.noticeFiles(notices->current().value("noticeId").toULongLong()).size(),
                1);
            QSignalSpy requested(notices, &NoticeModel::filesRequested);
            click(window, show);
            QTRY_COMPARE(requested.size(), 1);
            QTRY_VERIFY(notices->filesOpen());
            QTRY_COMPARE(notices->count(), 0);
            QCOMPARE(notices->files().size(), 1);
            QCOMPARE(notices->files().first().toMap().value("path").toString(),
                     u"/Music/skipped.flac"_s);
            auto *back = noticeButton(u"Back"_s);
            QVERIFY(back);
            click(window, back);
            QTRY_VERIFY(!notices->filesOpen());
            QCOMPARE(window.property("page").toInt(), 1);
            // Real Library delete/undo flow; the toast must yield its main position.
            notices->collect({{}, u"done"_s, {}, u"7 files skipped"_s, 7}, partial, {});
            QVERIFY(waitLoaded(browser));
            const auto rows = browser->browser().rows();
            const auto pick = std::find_if(rows.begin(), rows.end(),
                                           [](const auto &row) { return row.canTrash; });
            QVERIFY(pick != rows.end());
            browser->act(BrowserModel::Trash, int(pick - rows.begin()), pick->id);
            QTRY_VERIFY(!browser->trashPath().isEmpty());
            browser->confirmTrash();
            QTRY_VERIFY(!notices->undoMessage().isEmpty());
            QTRY_COMPARE(notices->count(), 1); // Undo does not add its own success to the count.
            QTRY_COMPARE(shownNoticeTexts().size(), 1);
            QTRY_COMPARE(shownNoticeTexts().first()->property("text").toString(),
                         notices->undoMessage());
            sweepScreen(app, sweep, u"Notices > Undo priority"_s);
            checkSurface();
            capture(u"frame-8-undo"_s);
            count = noticeButton(notices->count() == 1
                                     ? u"Show 1 notice"_s
                                     : u"Show all %1 notices"_s.arg(notices->count()));
            QVERIFY(count);
            click(window, count);
            QTRY_VERIFY(browser->undoPaused());
            QTest::keyClick(&window, Qt::Key_Escape);
            QTRY_VERIFY(!browser->undoPaused());
            auto *undo = noticeButton(u"Undo deletion"_s);
            QVERIFY(undo);
            click(window, undo);
            QTRY_VERIFY(notices->undoMessage().isEmpty());
            QTRY_COMPARE(shownNoticeTexts().size(), 1);
            clear();
        });
    }

    void deviceIdleAndSettings() {
        run(u"idle"_s, [this](App &app, Sweep &sweep) {
            sweepDevice(app, sweep, u"idle"_s);
            if (QTest::currentTestFailed())
                return;
            sweepSettings(app, sweep);
        });
        verifyOpened({u"folderKindMenu"_s, u"color palette"_s});
    }

    void libraryMusic() { runLibraryType(u"music"_s, false); }
    void libraryMusicAtMinimum() { runLibraryType(u"music"_s, true); }
    void libraryMusicVideos() { runLibraryType(u"music-videos"_s, false); }
    void libraryMusicVideosAtMinimum() { runLibraryType(u"music-videos"_s, true); }

    void libraryFiles() { runLibraryFiles(false); }
    void libraryFilesAtMinimum() { runLibraryFiles(true); }

    void libraryScoped() {
        run(u"idle"_s, [this](App &app, Sweep &sweep) { sweepScopedLibrary(app, sweep); });
        verifyLibraryMenusOpened();
    }

    void syncing() {
        run(u"syncing"_s,
            [this](App &app, Sweep &sweep) { sweepDevice(app, sweep, u"syncing"_s); });
    }

    void needsAttention() {
        run(u"failed-import"_s,
            [this](App &app, Sweep &sweep) { sweepDevice(app, sweep, u"needs attention"_s); });
    }

    void wizard() {
        run(u"wizard"_s, [this](App &app, Sweep &sweep) { sweepWizard(app, sweep); });
    }
};

QTEST_MAIN(NoTruncationTest)
#include "tst_no_truncation.moc"
