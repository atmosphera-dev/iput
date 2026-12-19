// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "browser-model.h"
#include "portal-chooser.h"

class ChooserControl;

class ChooserBridge : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Use AppSession.chooser")
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)

public:
    ChooserBridge(AppSession &session, QDBusConnection bus);
    bool busy() const { return m_request.id != 0; }
    Q_INVOKABLE void requestDevice(const QString &guid);

signals:
    void busyChanged();
    void deviceRequested(const QString &guid);

private:
    friend class ChooserControl;
    bool pending(const ChooserControl &control) const;
    void start(ChooserControl &control);
    void cancel(const ChooserControl &control);
    void revalidate(const ChooserControl &control);
    void complete(int id, const QString &path = {}, const QString &error = {});
    void resumeDeviceRequest();

    struct Request {
        int id = 0, generation = 0;
        QPointer<ChooserControl> control;
        QString kind, label;
    };
    AppSession &m_session;
    iput::app::PortalChooser m_portal;
    Request m_request;
    QString m_deferredGuid;
};

class ChooserControl : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(BrowserModel *folders READ folders WRITE setFolders NOTIFY changed)
    Q_PROPERTY(EditDraft *draft READ draft WRITE setDraft NOTIFY changed)
    Q_PROPERTY(bool shown READ shown WRITE setShown NOTIFY changed)
    Q_PROPERTY(QString folderKind READ folderKind NOTIFY changed)
    Q_PROPERTY(bool pending READ pending NOTIFY changed)
    Q_PROPERTY(bool ready READ ready NOTIFY changed)
    Q_PROPERTY(bool canChoose READ canChoose NOTIFY changed)

public:
    explicit ChooserControl(QObject *parent = nullptr);
    ~ChooserControl() override;
    BrowserModel *folders() const { return m_folders; }
    EditDraft *draft() const { return m_draft; }
    bool shown() const { return m_shown; }
    QString folderKind() const { return m_folderKind; }
    void setFolders(BrowserModel *folders);
    void setDraft(EditDraft *draft);
    void setShown(bool shown);
    bool pending() const;
    bool ready() const;
    bool canChoose() const;
    Q_INVOKABLE void pickFolderKind(const QString &kind);
    Q_INVOKABLE void choose();
    Q_INVOKABLE void cancel();

signals:
    void changed();

private:
    void revalidate();
    AppSession &m_session;
    ChooserBridge &m_bridge;
    QPointer<BrowserModel> m_folders;
    QPointer<EditDraft> m_draft;
    QString m_folderKind;
    bool m_shown = false;
};
