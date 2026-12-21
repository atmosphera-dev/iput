// SPDX-License-Identifier: GPL-3.0-or-later
#include "settings-bridge.h"
#include "chooser-bridge.h"

using namespace IPut::Client;
using namespace Qt::StringLiterals;

namespace {
QVariantList choiceRows(ChoiceKind kind) {
    QVariantList rows;
    for (const auto &choice : choices(kind))
        rows.append(QVariantMap{
            {u"key"_s, choice.key}, {u"name"_s, choice.label}, {u"detail"_s, choice.detail}});
    return rows;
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
} // namespace

QStringList ChoiceCatalog::folderLabels(const QString &committedKind) const {
    QStringList labels;
    for (const auto &choice : committedFolderChoices(committedKind))
        labels.append(choice.label);
    return labels;
}
int ChoiceCatalog::folderIndex(const QString &key) const {
    const auto options = committedFolderChoices(key);
    for (int i = 0; i < options.size(); ++i)
        if (options.at(i).key == key)
            return i;
    return -1;
}
QString ChoiceCatalog::folderKey(const QString &committedKind, int index) const {
    return committedFolderChoices(committedKind).value(index).key;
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
QVariantList ChoiceCatalog::mediaTabs() const {
    return choiceRows(ChoiceKind::MediaView);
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
    m_device = device;
    if (device)
        connect(device, &DeviceHandle::changed, this, &SettingsPanel::syncDraft);
    syncDraft();
    emit deviceChanged();
}

void SettingsPanel::syncDraft() {
    m_rename.revalidate(settingsContext(m_device));
    emit changed();
}

QString SettingsPanel::nameText() const {
    return m_rename.text(m_device ? m_device->name() : QString());
}

void SettingsPanel::editName(const QString &text) {
    m_rename.edit(settingsContext(m_device), text);
    emit changed();
}

void SettingsPanel::commitName() {
    if (m_device)
        m_device->writeSettings(m_rename.commit(settingsContext(m_device), m_device->name()));
    emit changed();
}

void SettingsPanel::discardName() {
    m_rename.discard();
    emit changed();
}

ColorSelection::ColorSelection(QObject *parent) : QObject(parent) {
    connect(&AppSession::current(), &AppSession::generationChanged, this,
            &ColorSelection::revalidate);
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
                    m_folders ? m_folders->readError() : QString()});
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
