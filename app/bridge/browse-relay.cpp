// SPDX-License-Identifier: GPL-3.0-or-later
#include "browse-relay.h"
#include "app-session.h"

using namespace IPut::Client;
using namespace Qt::StringLiterals;

namespace {
QVariantMap rowRoles(const Item &row) {
#define ROLE(name)                                                                                 \
    {                                                                                              \
        QStringLiteral(#name), QVariant::fromValue(row.name)                                       \
    }
    return {ROLE(id),
            ROLE(kind),
            ROLE(title),
            ROLE(artist),
            ROLE(album),
            ROLE(albumArtist),
            ROLE(trackNumber),
            ROLE(discNumber),
            ROLE(durationMs),
            ROLE(sizeBytes),
            ROLE(count),
            ROLE(state),
            ROLE(progress),
            ROLE(artwork),
            ROLE(available),
            ROLE(reason),
            ROLE(needsInfo),
            ROLE(canCleanUp),
            ROLE(canEdit),
            ROLE(needsInfoReason),
            ROLE(cleanUpLabel),
            ROLE(editLabel),
            ROLE(categoryCleanUpLabel),
            ROLE(image),
            ROLE(previewPath),
            ROLE(videoResolution),
            ROLE(sizeText),
            ROLE(subtitle),
            ROLE(marker),
            ROLE(markerIcon),
            ROLE(countText),
            ROLE(durationText),
            ROLE(needsInfoLabel),
            ROLE(undoToken),
            ROLE(undoLabel),
            ROLE(editDialogTitle),
            ROLE(unsetTrackLabel),
            ROLE(emptyCoverLabel),
            ROLE(chooseCoverLabel),
            ROLE(path),
            ROLE(displayPath),
            ROLE(openLabel),
            ROLE(folderKind),
            ROLE(kindLabel),
            ROLE(detail),
            ROLE(stageIds),
            ROLE(memberIds),
            ROLE(canPreview),
            ROLE(video),
            ROLE(showSize),
            ROLE(showTrackNumber),
            ROLE(add),
            ROLE(remove),
            ROLE(save),
            ROLE(canUndo)};
#undef ROLE
}
} // namespace

int BrowseRelay::request(bool library, DeviceHandle *device, const QString &view,
                         const QString &parent) {
    auto &service = AppSession::create(nullptr, nullptr)->connection();
    if (m_next == 0) {
        connect(&service, &ServiceConnection::intentFinished, this,
                [this](quint64 id, const QVariant &value, const QString &error, const QString &) {
                    if (!m_calls.contains(id))
                        return;
                    const auto requestId = m_calls.take(id);
                    const auto result = value.value<BrowseResult>();
                    QVariantList rows;
                    rows.reserve(result.rows.size());
                    for (const auto &row : result.rows)
                        rows.append(rowRoles(row));
                    emit completed(requestId, rows, result.summary,
                                   error.isEmpty() ? QString() : u"Could not load this list."_s);
                });
    }
    const BrowseTarget target{library ? BrowseTarget::Surface::Library
                                      : BrowseTarget::Surface::Staging,
                              device ? QDBusObjectPath(device->objectPath()) : QDBusObjectPath{}};
    const auto id = service.browse(target, view, {parent, {}, {}});
    m_calls.insert(id, ++m_next);
    return m_next;
}
