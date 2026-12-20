// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "browser.h"

#include <QUrl>
#include <limits>

namespace IPut::Client {

struct EditSubmission {
    QString id;
    QVariantMap fields;
    QString label;
};

class EditDraft {
public:
    static constexpr int MaxTrack = std::numeric_limits<qint32>::max();

    bool begin(const Browser &browser, qsizetype index, const QString &id);
    bool validate(const Browser &browser);
    void clear();
    bool active() const { return m_initial.has_value(); }
    const Item &initial() const;
    const QString &title() const { return m_title; }
    const QString &artist() const { return m_artist; }
    const QString &album() const { return m_album; }
    int trackNumber() const { return m_track; }
    QUrl currentCover() const;
    QUrl cover() const;
    QString coverName() const;
    void setTitle(const QString &value);
    void setArtist(const QString &value);
    void setAlbum(const QString &value);
    void setTrackNumber(qint64 value);
    void chooseCover(const QString &path);
    QVariantMap changes() const;
    std::optional<EditSubmission> submit(const Browser &browser);

private:
    const Item *liveRow(const Browser &browser) const;
    quint64 m_context = 0;
    bool m_library = false;
    std::optional<Item> m_initial;
    QString m_title, m_artist, m_album, m_coverPath;
    int m_track = 0;
};

struct SaveSubmission {
    QString id, folder;
};

class SaveDraft {
public:
    bool begin(const Browser &browser, qsizetype index, const QString &id);
    bool validate(const Browser &browser);
    QList<Item> destinations(const Browser &browser, const QList<Item> &folders) const;
    QString noDestinationText(const Browser &browser) const;
    void clear() { m_id.clear(); }
    bool active() const { return !m_id.isEmpty(); }
    std::optional<SaveSubmission> submit(const Browser &browser, const QList<Item> &folders,
                                         qsizetype index, const QString &id);

private:
    const Item *liveRow(const Browser &browser) const;
    quint64 m_context = 0;
    QString m_id;
};

} // namespace IPut::Client
