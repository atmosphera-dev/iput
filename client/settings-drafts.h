// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QJsonObject>
#include <optional>

namespace IPut::Client {

struct SettingsContext {
    int generation = 0;
    quint64 incarnation = 0;
    QString path;
    bool ready = false;

    bool operator==(const SettingsContext &) const = default;
    bool valid() const { return ready && incarnation != 0 && !path.isEmpty(); }
};

enum class AppearancePart { Body, Wheel };
std::optional<AppearancePart> appearancePart(const QString &key);
QJsonObject deviceNamePatch(const QString &name);
QJsonObject colorPatch(AppearancePart part, const QString &color);
QJsonObject resetColorPatch(AppearancePart part);
QJsonObject accentPatch(const QString &key);
QJsonObject plugActionPatch(const QString &key);
QJsonObject framingPatch(const QString &key);
QJsonObject audioFormatPatch(const QString &key);
QJsonObject appIconPatch(const QString &key);
QJsonObject syncEjectLinkPatch(bool linked);

class RenameDraft {
public:
    void edit(const SettingsContext &context, const QString &value);
    void revalidate(const SettingsContext &context);
    QString text(const QString &committed) const;
    QJsonObject commit(const SettingsContext &context, const QString &committed);
    void discard() { m_context.reset(); }

private:
    std::optional<SettingsContext> m_context;
    QString m_value;
};

class ColorDraft {
public:
    bool begin(const SettingsContext &context, std::optional<AppearancePart> part);
    bool revalidate(const SettingsContext &context, std::optional<AppearancePart> part);
    bool active() const { return m_part.has_value(); }
    void discard() { m_part.reset(); }
    QJsonObject commit(const SettingsContext &context, std::optional<AppearancePart> part,
                       const QString &color);

private:
    SettingsContext m_context;
    std::optional<AppearancePart> m_part;
};

} // namespace IPut::Client
