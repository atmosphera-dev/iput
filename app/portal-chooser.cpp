// SPDX-License-Identifier: GPL-3.0-or-later
#include "portal-chooser.h"

#include <QCoreApplication>
#include <QDBusMetaType>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QDir>
#include <QHash>
#include <QPointer>
#include <QUrl>
#include <QUuid>
#include <limits>
#include <utility>

namespace iput::app::portal {

struct Pattern {
    uint type;
    QString value;
};
struct Filter {
    QString label;
    QList<Pattern> patterns;
};
using Filters = QList<Filter>;

QDBusArgument &operator<<(QDBusArgument &stream, const Pattern &pattern) {
    stream.beginStructure();
    stream << pattern.type << pattern.value;
    stream.endStructure();
    return stream;
}
const QDBusArgument &operator>>(const QDBusArgument &stream, Pattern &pattern) {
    stream.beginStructure();
    stream >> pattern.type >> pattern.value;
    stream.endStructure();
    return stream;
}
QDBusArgument &operator<<(QDBusArgument &stream, const Filter &filter) {
    stream.beginStructure();
    stream << filter.label << filter.patterns;
    stream.endStructure();
    return stream;
}
const QDBusArgument &operator>>(const QDBusArgument &stream, Filter &filter) {
    stream.beginStructure();
    stream >> filter.label >> filter.patterns;
    stream.endStructure();
    return stream;
}

} // namespace iput::app::portal

namespace iput::app {
using namespace Qt::StringLiterals;

namespace {
const auto desktop = u"org.freedesktop.portal.Desktop"_s;
const auto desktopPath = u"/org/freedesktop/portal/desktop"_s;
const auto requestInterface = u"org.freedesktop.portal.Request"_s;
const auto requestPrefix = desktopPath + u"/request/"_s;
const auto unavailable =
    u"The desktop file chooser is unavailable. Check your desktop portal and try again."_s;

void closeRequest(const QDBusConnection &bus, const QString &path) {
    auto call = QDBusMessage::createMethodCall(desktop, path, requestInterface, u"Close"_s);
    call.setAutoStartService(false);
    bus.asyncCall(call);
}
} // namespace

struct PortalChooser::Request {
    struct Response {
        uint code;
        QVariantMap results;
    };

    int id;
    PortalSelection selection;
    QString expectedPath;
    QString path;
    QHash<QString, Response> earlyResponses;
    bool abandoned = false;
};

QVariantMap buildPortalOptions(PortalSelection selection, const QString &token) {
    const bool directory = selection == PortalSelection::Folder;
    QVariantMap options{{u"handle_token"_s, token},
                        {u"modal"_s, true},
                        {u"multiple"_s, false},
                        {u"directory"_s, directory}};
    if (!directory) {
        qDBusRegisterMetaType<portal::Pattern>();
        qDBusRegisterMetaType<portal::Filter>();
        qDBusRegisterMetaType<portal::Filters>();
        // Portal filter pattern type 1 is a MIME type (0 is a glob).
        options.insert(u"filters"_s, QVariant::fromValue(portal::Filters{
                                         {u"JPEG and PNG images"_s,
                                          {{1, u"image/jpeg"_s}, {1, u"image/png"_s}}}}));
    }
    return options;
}

QString parsePortalResponseUris(const QVariantMap &results) {
    const auto value = results.value(u"uris"_s);
    const auto uris = value.metaType() == QMetaType::fromType<QDBusArgument>()
                          ? qdbus_cast<QStringList>(value.value<QDBusArgument>())
                          : value.toStringList();
    if (uris.size() != 1)
        return {};
    const QUrl uri(uris.front(), QUrl::StrictMode);
    if (!uri.isValid() || !uri.isLocalFile() || !uri.host().isEmpty() || uri.hasQuery() ||
        uri.hasFragment())
        return {};
    auto path = uri.toLocalFile();
    if (!QDir::isAbsolutePath(path) || path.startsWith(u"//") || path.contains(QChar::Null))
        return {};
    // Lexical normalization can change what link/.. resolves to.
    if (path.size() > 1 && path.endsWith(u'/'))
        path.chop(1);
    return path;
}

PortalChooser::PortalChooser(QObject *parent)
    : PortalChooser(QDBusConnection::sessionBus(), parent) {}

PortalChooser::PortalChooser(QDBusConnection bus, QObject *parent)
    : QObject(parent), m_bus(std::move(bus)) {
    auto *watcher =
        new QDBusServiceWatcher(desktop, m_bus, QDBusServiceWatcher::WatchForOwnerChange, this);
    connect(watcher, &QDBusServiceWatcher::serviceOwnerChanged, this, &PortalChooser::ownerChanged);
}

PortalChooser::~PortalChooser() {
    abandon();
}

int PortalChooser::chooseFolder(const QString &title) {
    return choose(PortalSelection::Folder, title);
}
int PortalChooser::chooseImage(const QString &title) {
    return choose(PortalSelection::Image, title);
}

int PortalChooser::choose(PortalSelection selection, const QString &title) {
    if (busy())
        return 0;
    const auto token = u"iput_"_s + QUuid::createUuid().toString(QUuid::Id128);
    auto sender = m_bus.baseService().mid(1);
    sender.replace(u'.', u'_');
    m_lastId = m_lastId == std::numeric_limits<int>::max() ? 1 : m_lastId + 1;
    const auto request = std::make_shared<Request>();
    request->id = m_lastId;
    request->selection = selection;
    request->expectedPath = requestPrefix + sender + u'/' + token;

    // Listen before OpenFile. A portal can send Response before it returns the handle,
    // including on a different path than the modern handle_token convention predicts.
    if (!m_subscribed)
        m_subscribed = m_bus.connect(desktop, QString(), requestInterface, u"Response"_s, this,
                                     SLOT(response(uint, QVariantMap, QDBusMessage)));
    m_request = request;
    emit busyChanged();
    if (!m_subscribed) {
        QMetaObject::invokeMethod(
            this,
            [this, request] {
                if (m_request == request)
                    fail(unavailable);
            },
            Qt::QueuedConnection);
        return request->id;
    }

    auto call = QDBusMessage::createMethodCall(
        desktop, desktopPath, u"org.freedesktop.portal.FileChooser"_s, u"OpenFile"_s);
    call << QString() << title << buildPortalOptions(selection, token);
    auto *watcher =
        new QDBusPendingCallWatcher(m_bus.asyncCall(call, 30000), QCoreApplication::instance());
    connect(watcher, &QDBusPendingCallWatcher::finished, watcher,
            [chooser = QPointer(this), request, bus = m_bus](QDBusPendingCallWatcher *done) {
                const QDBusPendingReply<QDBusObjectPath> reply = *done;
                done->deleteLater();
                // Keep the pending call alive after the control closes, so a late handle
                // (even an unexpected one) can still be closed on the originating portal.
                if (request->abandoned) {
                    if (!reply.isError())
                        closeRequest(bus, reply.value().path());
                } else if (chooser && chooser->m_request == request) {
                    chooser->openFinished(reply.reply());
                }
            });
    return request->id;
}

void PortalChooser::openFinished(const QDBusMessage &message) {
    const QDBusPendingReply<QDBusObjectPath> reply(message);
    if (reply.isError()) {
        fail(unavailable);
        return;
    }
    m_request->path = reply.value().path();
    const auto pending = std::exchange(m_request->earlyResponses, {});
    const auto early = pending.find(m_request->path);
    if (early != pending.end())
        complete(early->code, early->results);
}

void PortalChooser::response(uint code, const QVariantMap &results, const QDBusMessage &message) {
    if (!m_request)
        return;
    // QtDBus matches the service's current owner for this signal subscription;
    // its method replies do not expose a sender. Match the exact returned handle.
    if (m_request->path.isEmpty()) {
        m_request->earlyResponses.insert(message.path(), {code, results});
    } else if (m_request->path == message.path()) {
        complete(code, results);
    }
}

void PortalChooser::complete(uint code, const QVariantMap &results) {
    const auto request = std::exchange(m_request, {});
    emit busyChanged();
    if (code == 1) {
        emit cancelled(request->id);
    } else if (code != 0) {
        emit failed(request->id, u"The desktop file chooser closed without a selection."_s);
    } else {
        const auto path = parsePortalResponseUris(results);
        if (path.isEmpty())
            emit failed(request->id, u"Choose one local folder or file, not a remote address."_s);
        else if (request->selection == PortalSelection::Folder)
            emit folderChosen(request->id, path);
        else
            emit imageChosen(request->id, path);
    }
}

void PortalChooser::abandon() {
    if (const auto request = std::exchange(m_request, {})) {
        request->abandoned = true;
        if (m_subscribed)
            closeRequest(m_bus, request->path.isEmpty() ? request->expectedPath : request->path);
    }
}

void PortalChooser::cancel(int requestId) {
    if (m_request && m_request->id == requestId) {
        abandon();
        emit busyChanged();
        emit cancelled(requestId);
    }
}

void PortalChooser::fail(const QString &message) {
    const auto request = std::exchange(m_request, {});
    emit busyChanged();
    emit failed(request->id, message);
}

void PortalChooser::ownerChanged(const QString &, const QString &oldOwner, const QString &) {
    if (m_request && !oldOwner.isEmpty()) {
        m_request->abandoned = true;
        fail(unavailable);
    }
}

} // namespace iput::app
