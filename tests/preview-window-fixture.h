// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "accent-bridge.h"
#include "preview-player.h"
#include "video-surface.h"

#include <QQmlAbstractUrlInterceptor>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <memory>

namespace iput::test {

class PreviewAppFiles : public QQmlAbstractUrlInterceptor {
    QUrl intercept(const QUrl &url, DataType) override {
        const QString path = url.path();
        constexpr QLatin1StringView module("/qt/qml/IPut/App/");
        constexpr QLatin1StringView assets("/iput/");
        if (url.scheme() == QLatin1StringView("qrc")) {
            if (path.startsWith(module))
                return QUrl::fromLocalFile(QStringLiteral(IPUT_QML_BUILD "/IPut/App/") +
                                           path.mid(module.size()));
            if (path.startsWith(assets))
                return QUrl::fromLocalFile(QStringLiteral(IPUT_APP_SOURCE "/") +
                                           path.mid(assets.size()));
        }
        return url;
    }
};

class PreviewWindow {
public:
    static void registerTypes() {
        qmlRegisterTypesAndRevisions<AccentBridge, PreviewPlayer, preview::VideoSurface>("IPut.App",
                                                                                         1);
        qmlRegisterModule("IPut.App", 1, 0);
    }

    explicit PreviewWindow(const QByteArray &qml) {
        engine.addImportPath(QStringLiteral(IPUT_QML_BUILD));
        engine.addUrlInterceptor(&files);
        component.setData(qml, QUrl(QStringLiteral("file:///preview-window.qml")));
        root.reset(component.createWithInitialProperties(
            {{QStringLiteral("player"), QVariant::fromValue(&player)}}));
    }

    QQuickWindow *window() const { return qobject_cast<QQuickWindow *>(root.get()); }

    PreviewPlayer player;
    PreviewAppFiles files;
    QQmlEngine engine;
    QQmlComponent component{&engine};
    std::unique_ptr<QObject> root;
};

inline QRectF sceneRect(const QQuickItem *item) {
    return item->mapRectToScene(QRectF(QPointF{}, item->size()));
}

} // namespace iput::test
