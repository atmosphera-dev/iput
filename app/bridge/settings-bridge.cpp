// SPDX-License-Identifier: GPL-3.0-or-later
#include "settings-bridge.h"
#include "chooser-bridge.h"
#include "palette-data.h"

#include <QJsonArray>
#include <QJsonDocument>

using namespace IPut::Client;
using namespace Qt::StringLiterals;

namespace {
QVariantList choiceRows(const QList<Choice> &options) {
    QVariantList rows;
    for (const auto &choice : options)
        rows.append(QVariantMap{
            {u"key"_s, choice.key}, {u"name"_s, choice.label}, {u"detail"_s, choice.detail}});
    return rows;
}

QVariantList choiceRows(ChoiceKind kind) {
    return choiceRows(choices(kind));
}

QList<Choice> committedFolderChoices(const QString &committedKind) {
    constexpr auto kind = ChoiceKind::Folder;
    auto options = choices(kind);
    if (choiceIndex(kind, committedKind) < 0) {
        const auto label = choiceLabel(kind, committedKind);
        if (!label.isEmpty())
            options.append(Choice{committedKind, label, {}});
    }
    return options;
}

SettingsContext settingsContext(const DeviceHandle *device) {
    return device ? device->settingsContext() : SettingsContext{};
}

QStringList featuredColorNames(AppearancePart part) {
    if (part == AppearancePart::Body)
        return {u"Silver (Metal)"_s, u"Black (Metal)"_s, u"White Matte (Metal)"_s,
                u"Blue Sky (Metal)"_s, u"Pink Light (Metal)"_s};
    return {u"White"_s, u"Grey"_s, u"Black"_s, u"Blue Light"_s, u"Pink Light"_s};
}

ColorEntry featuredEntry(const PaletteColor &color) {
    return {color.hex, color.label, color.material};
}

const QJsonObject &shippedPalette() {
    static const QJsonObject palette =
        QJsonDocument::fromJson(QByteArray(iput::app::paletteJson)).object();
    return palette;
}

enum ColorRole { HexRole = Qt::UserRole + 1, LabelRole, MaterialRole, SelectedRole };
} // namespace

QList<PaletteColor> paletteColors(const QJsonObject &palette, AppearancePart part) {
    QList<PaletteColor> colors;
    const auto key = part == AppearancePart::Body ? u"body"_s : u"wheel"_s;
    for (const auto &value : palette.value(key).toArray()) {
        const auto color = value.toObject();
        colors.append({color.value(u"name"_s).toString(), color.value(u"label"_s).toString(),
                       color.value(u"material"_s).toString(), color.value(u"hex"_s).toString()});
    }
    return colors;
}

QString normalizedColor(const QString &color) {
    const auto parsed = QColor::fromString(color);
    return parsed.isValid() ? parsed.name(QColor::HexRgb).toUpper() : QString();
}

bool sameColor(const QString &first, const QString &second) {
    const auto key = normalizedColor(first);
    return !key.isEmpty() && key == normalizedColor(second);
}

QList<ColorEntry> colorRow(AppearancePart part, const QString &current,
                           const ColorEntry &defaultColor, const QList<PaletteColor> &palette) {
    const auto find = [&](const auto &matches) {
        return std::find_if(palette.cbegin(), palette.cend(), matches);
    };
    QList<ColorEntry> row{defaultColor};
    for (const auto &name : featuredColorNames(part))
        if (const auto found = find([&](const auto &color) { return color.name == name; });
            found != palette.cend())
            row.append(featuredEntry(*found));
    ColorEntry more{{}, u"More colors..."_s, {}};
    const auto selected = std::find_if(
        row.begin(), row.end(), [&](const auto &entry) { return sameColor(entry.hex, current); });
    const auto key = normalizedColor(current);
    if (selected != row.end()) {
        selected->selected = true;
    } else if (key.isEmpty()) {
        row.first().selected = true;
    } else {
        // A color picked from the full palette selects the palette button itself.
        const auto named = find([&](const auto &color) { return sameColor(color.hex, key); });
        more = {
            key, (named == palette.cend() ? key : named->name) + u" (from palette)"_s, {}, true};
    }
    row.append(more);
    return row;
}

int ColorRowModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : int(m_entries.size());
}

QVariant ColorRowModel::data(const QModelIndex &index, int role) const {
    if (!checkIndex(index, CheckIndexOption::IndexIsValid | CheckIndexOption::ParentIsInvalid))
        return {};
    const auto &entry = m_entries.at(index.row());
    switch (role) {
    case HexRole:
        return entry.hex;
    case LabelRole:
        return entry.label;
    case MaterialRole:
        return entry.material;
    case SelectedRole:
        return entry.selected;
    default:
        return {};
    }
}

QHash<int, QByteArray> ColorRowModel::roleNames() const {
    return {{HexRole, "hex"},
            {LabelRole, "label"},
            {MaterialRole, "material"},
            {SelectedRole, "selected"}};
}

void ColorRowModel::setEntries(const QList<ColorEntry> &entries) {
    const auto sameSwatch = [](const ColorEntry &first, const ColorEntry &second) {
        return first.hex == second.hex && first.label == second.label &&
               first.material == second.material;
    };
    qsizetype kept = 0;
    while (kept < m_entries.size() && kept < entries.size() &&
           sameSwatch(m_entries.at(kept), entries.at(kept)))
        ++kept;
    for (qsizetype row = 0; row < kept; ++row) {
        if (m_entries.at(row).selected == entries.at(row).selected)
            continue;
        m_entries[row].selected = entries.at(row).selected;
        emit dataChanged(index(int(row)), index(int(row)), {SelectedRole});
    }
    if (kept < m_entries.size()) {
        beginRemoveRows({}, int(kept), int(m_entries.size() - 1));
        m_entries.resize(kept);
        endRemoveRows();
    }
    if (kept < entries.size()) {
        beginInsertRows({}, int(kept), int(entries.size() - 1));
        m_entries.append(entries.mid(kept));
        endInsertRows();
    }
}

QVariantList ChoiceCatalog::folderChoices(const QString &committedKind) const {
    QVariantList rows;
    for (const auto &choice : committedFolderChoices(committedKind))
        rows.append(QVariantMap{{u"key"_s, choice.key},
                                {u"label"_s, choice.label},
                                {u"icon"_s, folderKindIcon(choice.key)}});
    return rows;
}
int ChoiceCatalog::folderIndex(const QString &key) const {
    const auto options = committedFolderChoices(key);
    for (int i = 0; i < options.size(); ++i)
        if (options.at(i).key == key)
            return i;
    return -1;
}
QVariantList ChoiceCatalog::accents() const {
    return choiceRows(ChoiceKind::Accent);
}
QVariantList ChoiceCatalog::appIcons() const {
    return choiceRows(ChoiceKind::AppIcon);
}
QVariantList ChoiceCatalog::plugActions() const {
    return choiceRows(ChoiceKind::PlugAction);
}
QVariantList ChoiceCatalog::backupPolicies() const {
    return choiceRows(ChoiceKind::BackupPolicy);
}
QVariantList ChoiceCatalog::framing() const {
    return choiceRows(ChoiceKind::Framing);
}

QVariantList ChoiceCatalog::audioFormats() const {
    return choiceRows(ChoiceKind::AudioFormat);
}
QVariantList ChoiceCatalog::mediaTabs() const {
    return choiceRows(stagingViews());
}

SettingsPanel::SettingsPanel(QObject *parent) : QObject(parent), m_session(AppSession::current()) {
    connect(m_session.devices(), &DeviceListModel::changed, this, &SettingsPanel::syncTarget);
    connect(&m_session, &AppSession::generationChanged, this, &SettingsPanel::syncDraft);
    syncTarget();
}

void SettingsPanel::selectDevice(DeviceHandle *device) {
    m_explicitSelection = true;
    m_selection = device ? device->objectPath() : QString();
    syncTarget();
}

void SettingsPanel::syncTarget() {
    const auto path =
        settingsDevicePath(m_session.devices()->paths(), m_selection, m_explicitSelection);
    auto *device = m_session.deviceAt(path);
    if (m_device == device)
        return;
    if (m_device)
        disconnect(m_device, nullptr, this, nullptr);
    m_submittedName.reset();
    m_device = device;
    if (device)
        connect(device, &DeviceHandle::changed, this, &SettingsPanel::syncDraft);
    syncDraft();
    emit deviceChanged();
}

void SettingsPanel::syncDraft() {
    m_rename.revalidate(settingsContext(m_device));
    if (!m_device || !m_device->hasPendingSettings())
        m_submittedName.reset();
    emit changed();
}

QString SettingsPanel::nameText() const {
    return m_rename.text(m_submittedName.value_or(m_device ? m_device->name() : QString()));
}

bool SettingsPanel::nameDiffers() const {
    return m_device && !m_device->ipodName().isEmpty() &&
           nameText().trimmed() != m_device->ipodName();
}

QString SettingsPanel::renameText() const {
    return u"Rename the iPod to \"%1\""_s.arg(nameText().trimmed());
}

void SettingsPanel::renameIpod() {
    if (!m_device || m_device->renamingIpod())
        return;
    const auto name = nameText();
    commitName();
    m_device->renameIpod(name);
}

void SettingsPanel::editName(const QString &text) {
    m_rename.edit(settingsContext(m_device), text);
    emit changed();
}

void SettingsPanel::commitName() {
    if (m_device) {
        const auto patch =
            m_rename.commit(settingsContext(m_device), m_submittedName.value_or(m_device->name()));
        if (!patch.isEmpty()) {
            m_submittedName = patch.value(u"name"_s).toString();
            m_device->writeSettings(patch);
        }
    }
    emit changed();
}

void SettingsPanel::discardName() {
    m_rename.discard();
    m_submittedName.reset();
    emit changed();
}

ColorSelection::ColorSelection(QObject *parent) : QObject(parent) {
    connect(&AppSession::current(), &AppSession::generationChanged, this,
            &ColorSelection::revalidate);
    syncRow();
}

SettingsContext ColorSelection::context() const {
    auto context = settingsContext(m_device);
    context.ready = context.ready && m_enabled;
    return context;
}

void ColorSelection::setDevice(DeviceHandle *device) {
    if (m_device == device)
        return;
    if (m_device)
        disconnect(m_device, nullptr, this, nullptr);
    m_device = device;
    if (device) {
        connect(device, &DeviceHandle::changed, this, &ColorSelection::revalidate);
        connect(device, &QObject::destroyed, this, &ColorSelection::revalidate);
    }
    revalidate();
}

void ColorSelection::setPart(const QString &part) {
    if (m_part == part)
        return;
    m_part = part;
    syncRow();
    revalidate();
}

void ColorSelection::setEnabled(bool enabled) {
    if (m_enabled == enabled)
        return;
    m_enabled = enabled;
    revalidate();
}

bool ColorSelection::begin() {
    const bool begun = m_draft.begin(context(), appearancePart(m_part));
    emit changed();
    return begun;
}

void ColorSelection::pick(const QString &hex) {
    if (const auto part = appearancePart(m_part); context().valid() && part)
        m_device->writeSettings(colorPatch(*part, hex));
}

void ColorSelection::apply(const QString &hex) {
    const auto patch = m_draft.commit(context(), appearancePart(m_part), hex);
    if (m_device)
        m_device->writeSettings(patch);
    emit changed();
}

void ColorSelection::discard() {
    if (m_draft.active()) {
        m_draft.discard();
        emit changed();
    }
}

void ColorSelection::setCurrent(const QColor &color) {
    if (m_current == color)
        return;
    m_current = color;
    syncRow();
}

void ColorSelection::setDefaultColor(const QColor &color) {
    if (m_defaultColor == color)
        return;
    m_defaultColor = color;
    syncRow();
}

void ColorSelection::setDefaultName(const QString &name) {
    if (m_defaultName == name)
        return;
    m_defaultName = name;
    syncRow();
}

namespace {
QVariantMap entryMap(const ColorEntry &entry) {
    return {{u"hex"_s, entry.hex},
            {u"label"_s, entry.label},
            {u"material"_s, entry.material},
            {u"selected"_s, entry.selected}};
}
} // namespace

QVariantMap ColorSelection::defaultEntry() const {
    return entryMap(m_row.value(0));
}

QVariantMap ColorSelection::paletteEntry() const {
    return entryMap(m_row.value(m_row.size() - 1));
}

bool ColorSelection::isCurrent(const QString &hex, const QColor &current) const {
    return current.isValid() && sameColor(hex, current.name());
}

void ColorSelection::syncRow() {
    const auto part = appearancePart(m_part).value_or(AppearancePart::Body);
    const ColorEntry defaultEntry{normalizedColor(m_defaultColor.name()), m_defaultName,
                                  u"Default"_s};
    m_row = colorRow(part, m_current.isValid() ? m_current.name() : QString(), defaultEntry,
                     paletteColors(shippedPalette(), part));
    m_choices.setEntries(m_row.mid(1, m_row.size() - 2));
    emit changed();
}

void ColorSelection::revalidate() {
    m_draft.revalidate(context(), appearancePart(m_part));
    emit changed();
}

SetupWizard::SetupWizard(QObject *parent) : QObject(parent), m_session(AppSession::current()) {
    connect(&m_session, &AppSession::generationChanged, this, &SetupWizard::sync);
    connect(m_session.chooser(), &ChooserBridge::busyChanged, this, &SetupWizard::sync);
    sync();
}

void SetupWizard::setDevice(DeviceHandle *device) {
    if (m_device == device)
        return;
    if (m_device)
        disconnect(m_device, nullptr, this, nullptr);
    m_device = device;
    if (device) {
        connect(device, &DeviceHandle::changed, this, &SetupWizard::sync);
        connect(device, &QObject::destroyed, this, &SetupWizard::sync);
    }
    sync();
}

void SetupWizard::setFolders(BrowserModel *folders) {
    if (m_folders == folders)
        return;
    if (m_folders)
        disconnect(m_folders, nullptr, this, nullptr);
    m_folders = folders;
    if (folders) {
        connect(folders, &BrowserModel::changed, this, &SetupWizard::sync);
        connect(folders, &QObject::destroyed, this, &SetupWizard::sync);
    }
    sync();
}

void SetupWizard::sync() {
    const auto *device = m_device.data();
    m_setup.update({settingsContext(device), device ? device->setupProgress() : SetupProgress{},
                    device ? device->suggestedName() : u"My iPod"_s,
                    device ? device->plugAction() : QString(),
                    device && device->hasPendingSettings(), m_session.chooser()->busy(),
                    m_folders && m_folders->hasRows(), m_folders && m_folders->loaded(),
                    m_folders ? m_folders->readError() : QString(),
                    device ? device->setupBlockedReason() : QString()});
    emit changed();
}

void SetupWizard::apply(const QJsonObject &patch) {
    if (m_device && !patch.isEmpty())
        m_device->writeSettings(patch);
    emit changed();
}

QString SetupWizard::plugActionLabel() const {
    return choiceLabel(ChoiceKind::PlugAction, plugAction());
}
QString SetupWizard::framingLabel() const {
    return choiceLabel(ChoiceKind::Framing, m_device ? m_device->videoFraming() : QString());
}
int SetupWizard::blockedPlugChoice() const {
    return setupBlockedPlugChoice(m_folders && m_folders->hasRows());
}
QVariantList SetupWizard::reachableTabs() const {
    return {m_setup.tabEnabled(0), m_setup.tabEnabled(1), m_setup.tabEnabled(2)};
}

QString SetupWizard::colorName(const QString &part, const QColor &color, const QColor &defaultColor,
                               const QVariantList &palette) const {
    return setupColorName(appearancePart(part).value_or(AppearancePart::Body), color.name(),
                          defaultColor.name(), palette);
}

void SetupWizard::editName(const QString &text) {
    apply(m_setup.editName(text));
}
void SetupWizard::finishNameEditing() {
    m_setup.finishNameEditing();
    emit changed();
}
void SetupWizard::pickPlugAction(const QString &key) {
    apply(m_setup.pickPlugAction(key));
}
void SetupWizard::selectTab(int index) {
    apply(m_setup.navigate(SetupDraft::Action::Tab, index));
}
void SetupWizard::back() {
    apply(m_setup.navigate(SetupDraft::Action::Back));
}
void SetupWizard::skip() {
    apply(m_setup.navigate(SetupDraft::Action::Skip));
}
void SetupWizard::advance() {
    apply(m_setup.navigate(SetupDraft::Action::Continue));
}
