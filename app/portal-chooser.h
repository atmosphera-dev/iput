// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDBusConnection>
#include <QDBusMessage>
#include <QObject>
#include <QVariantMap>
#include <QtQmlIntegration>
#include <memory>

namespace iput::app {

enum class PortalSelection { Folder, Image };
QVariantMap buildPortalOptions(PortalSelection selection, const QString &token);
QString parsePortalResponseUris(const QVariantMap &results);

class PortalChooser : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)

public:
    explicit PortalChooser(QObject *parent = nullptr);
    explicit PortalChooser(QDBusConnection bus, QObject *parent = nullptr);
    ~PortalChooser() override;

    bool busy() const { return bool(m_request); }
    Q_INVOKABLE int chooseFolder(const QString &title);
    Q_INVOKABLE int chooseImage(const QString &title);
    Q_INVOKABLE void cancel(int requestId);

signals:
    void busyChanged();
    void folderChosen(int requestId, const QString &path);
    void imageChosen(int requestId, const QString &path);
    void cancelled(int requestId);
    void failed(int requestId, const QString &message);

private slots:
    void response(uint code, const QVariantMap &results, const QDBusMessage &message);
    void ownerChanged(const QString &, const QString &oldOwner, const QString &);

private:
    struct Request;
    int choose(PortalSelection selection, const QString &title);
    void openFinished(const QDBusMessage &message);
    void complete(uint code, const QVariantMap &results);
    void abandon();
    void fail(const QString &message);

    QDBusConnection m_bus;
    std::shared_ptr<Request> m_request;
    int m_lastId = 0;
    bool m_subscribed = false;
};

} // namespace iput::app
