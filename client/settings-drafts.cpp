// SPDX-License-Identifier: GPL-3.0-or-later
#include "settings-drafts.h"
#include "choices.h"

namespace IPut::Client {
using namespace Qt::StringLiterals;

std::optional<AppearancePart> appearancePart(const QString &key) {
    if (key == u"body"_s)
        return AppearancePart::Body;
    if (key == u"wheel"_s)
        return AppearancePart::Wheel;
    return std::nullopt;
}

QJsonObject deviceNamePatch(const QString &name) {
    return {{u"name"_s, name}};
}

static QString colorKey(AppearancePart part) {
    return part == AppearancePart::Body ? u"bodyColor"_s : u"wheelColor"_s;
}

QJsonObject colorPatch(AppearancePart part, const QString &color) {
    return {{colorKey(part), color}};
}

QJsonObject resetColorPatch(AppearancePart part) {
    return {{colorKey(part), QJsonValue::Null}};
}

static QJsonObject choicePatch(ChoiceKind kind, const QString &field, const QString &key) {
    return choiceIndex(kind, key) < 0 ? QJsonObject() : QJsonObject{{field, key}};
}

QJsonObject accentPatch(const QString &key) {
    return choicePatch(ChoiceKind::Accent, u"accent"_s, key);
}

QJsonObject plugActionPatch(const QString &key) {
    return choicePatch(ChoiceKind::PlugAction, u"plugAction"_s, key);
}

QJsonObject framingPatch(const QString &key) {
    return choicePatch(ChoiceKind::Framing, u"videoFraming"_s, key);
}

QJsonObject audioFormatPatch(const QString &key) {
    return choicePatch(ChoiceKind::AudioFormat, u"audioFormat"_s, key);
}

QJsonObject appIconPatch(const QString &key) {
    return choicePatch(ChoiceKind::AppIcon, u"appIconStyle"_s, key);
}

QJsonObject syncEjectLinkPatch(bool linked) {
    return {{u"linkSyncEject"_s, linked}};
}

void RenameDraft::edit(const SettingsContext &context, const QString &value) {
    if (!context.valid())
        return;
    m_context = context;
    m_value = value;
}

void RenameDraft::revalidate(const SettingsContext &context) {
    if (m_context && *m_context != context)
        discard();
}

QString RenameDraft::text(const QString &committed) const {
    return m_context ? m_value : committed;
}

QJsonObject RenameDraft::commit(const SettingsContext &context, const QString &committed) {
    revalidate(context);
    const bool changed = m_context && m_value != committed;
    discard();
    // Settings submits the exact changed text; the daemon owns its validation.
    return changed ? deviceNamePatch(m_value) : QJsonObject();
}

bool ColorDraft::begin(const SettingsContext &context, std::optional<AppearancePart> part) {
    m_context = context;
    m_part = context.valid() ? part : std::nullopt;
    return active();
}

bool ColorDraft::revalidate(const SettingsContext &context, std::optional<AppearancePart> part) {
    if (m_context != context || m_part != part)
        discard();
    return active();
}

QJsonObject ColorDraft::commit(const SettingsContext &context, std::optional<AppearancePart> part,
                               const QString &color) {
    if (!revalidate(context, part))
        return {};
    const auto patch = colorPatch(*m_part, color);
    discard();
    return patch;
}

} // namespace IPut::Client
