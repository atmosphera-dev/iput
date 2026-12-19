// SPDX-License-Identifier: GPL-3.0-or-later
#include "choices.h"
#include "settings.h"
#include "setup.h"

#include <QtTest>

using namespace IPut::Client;
using namespace Qt::StringLiterals;

namespace {
const SettingsContext first{1, 1, u"/device/one"_s, true};
const SettingsContext second{1, 2, u"/device/two"_s, true};
const auto nameKey = u"name"_s;
const auto stepKey = u"setupStep"_s;
using Action = SetupDraft::Action;

SetupState initial() {
    return {first, {}, u"Suggested"_s, u"sync-eject"_s};
}
} // namespace

class SetupSettingsTest : public QObject {
    Q_OBJECT

private slots:
    void setupNameAndNavigation() {
        SetupDraft draft;
        auto state = initial();
        draft.update(state);
        QCOMPARE(draft.name(), state.suggestedName);
        QVERIFY(draft.tabEnabled(0));
        QVERIFY(!draft.tabEnabled(1));
        QVERIFY(!draft.backEnabled());
        QVERIFY(!draft.skipEnabled());
        QVERIFY(draft.navigate(Action::Tab, 1).isEmpty());
        QVERIFY(draft.navigate(Action::Tab, -1).isEmpty());
        QVERIFY(draft.navigate(Action::Tab, 0).isEmpty());
        QVERIFY(draft.navigate(Action::Back).isEmpty());
        QVERIFY(draft.navigate(Action::Skip).isEmpty());
        QCOMPARE(draft.editName(u"  Athena "_s), (QJsonObject{{nameKey, u"Athena"_s}}));
        QCOMPARE(draft.nameText(), u"  Athena "_s);
        QVERIFY(draft.editName(u"  "_s).isEmpty());
        QCOMPARE(draft.nameText(), u"  "_s);
        QCOMPARE(draft.name(), u"Athena"_s);
        draft.finishNameEditing();
        QCOMPARE(draft.nameText(), u"Athena"_s);

        state.chooserBusy = true;
        draft.update(state);
        QVERIFY(!draft.continueEnabled());
        QVERIFY(draft.navigate(Action::Continue).isEmpty());
        state.chooserBusy = false;
        draft.update(state);
        QCOMPARE(draft.navigate(Action::Continue),
                 (QJsonObject{{stepKey, 1}, {nameKey, u"Athena"_s}}));
        QVERIFY(!draft.tabEnabled(0));
        QVERIFY(draft.navigate(Action::Continue).isEmpty());
        state.pending = true;
        draft.update(state);
        state.progress.observe(1);
        draft.update(state);
        QVERIFY(!draft.backEnabled());
        state.pending = false;
        draft.update(state);
        QCOMPARE(draft.name(), state.suggestedName);
        QVERIFY(draft.tabEnabled(1));
        QVERIFY(draft.skipEnabled());
        QVERIFY(draft.backEnabled());
        QCOMPARE(draft.navigate(Action::Back), (QJsonObject{{stepKey, 0}}));

        state.pending = true;
        draft.update(state);
        state.progress.observe(0);
        state.pending = false;
        draft.update(state);
        QVERIFY(draft.tabEnabled(1));
        QCOMPARE(draft.navigate(Action::Tab, 1),
                 (QJsonObject{{stepKey, 1}, {nameKey, state.suggestedName}}));
        state.pending = true;
        draft.update(state);
        state.progress.observe(1);
        state.pending = false;
        draft.update(state);
        QCOMPARE(draft.navigate(Action::Skip), (QJsonObject{{stepKey, 2}}));
    }

    void setupFinishAndInvalidContexts() {
        SetupDraft draft;
        auto state = initial();
        state.progress.observe(2);
        draft.update(state);
        QCOMPARE(draft.plugAction(), u"open"_s);
        QVERIFY(!draft.continueEnabled());
        QVERIFY(draft.navigate(Action::Continue).isEmpty());
        QVERIFY(draft.editName(u"wrong step"_s).isEmpty());
        const auto sync = u"sync-eject"_s;
        QVERIFY(draft.pickPlugAction(sync).isEmpty());
        QCOMPARE(choiceKey(ChoiceKind::PlugAction, setupBlockedPlugChoice(false)), sync);
        QCOMPARE(setupBlockedPlugChoice(true), -1);
        QVERIFY(!plugActionPatch(sync).isEmpty()); // Settings is not subject to the wizard rule.
        state.foldersLoaded = true;
        state.context.ready = false;
        draft.update(state);
        QVERIFY(draft.navigate(Action::Continue).isEmpty());
        QVERIFY(draft.pickPlugAction(u"open"_s).isEmpty());
        state.context.ready = true;
        draft.update(state);
        const auto plug = u"plugAction"_s;
        QCOMPARE(draft.navigate(Action::Continue), (QJsonObject{{nameKey, state.suggestedName},
                                                                {plug, u"open"_s},
                                                                {u"setupCompleted"_s, true}}));
        state.context = second;
        state.hasFolders = true;
        draft.update(state);
        QCOMPARE(draft.pickPlugAction(sync), (QJsonObject{{plug, sync}}));
        QVERIFY(draft.pickPlugAction(u"invalid"_s).isEmpty());
        QCOMPARE(draft.navigate(Action::Continue).value(plug).toString(), sync);

        state = initial();
        draft.update(state);
        draft.editName(u"Unsaved"_s);
        state.context = second;
        draft.update(state);
        QCOMPARE(draft.nameText(), state.suggestedName);
        state.context = {};
        draft.update(state);
        QVERIFY(draft.editName(u"No device"_s).isEmpty());
    }

    void renameOnlyChangedAndDiscarded() {
        RenameDraft draft;
        const auto committed = u"iPod"_s;
        QVERIFY(draft.commit(first, committed).isEmpty());
        draft.edit(first, committed);
        QVERIFY(draft.commit(first, committed).isEmpty());
        const auto raw = u"  Renamed  "_s;
        draft.edit(first, raw);
        QCOMPARE(draft.text(committed), raw);
        QCOMPARE(draft.commit(first, committed), (QJsonObject{{nameKey, raw}}));
        QCOMPARE(draft.text(committed), committed);
        draft.edit(first, raw);
        draft.discard();
        QVERIFY(draft.commit(first, committed).isEmpty());
        draft.edit(first, raw);
        QVERIFY(draft.commit(second, committed).isEmpty());
        draft.edit({}, raw);
        QCOMPARE(draft.text(committed), committed);
        draft.edit(first, raw);
        auto reconnected = first;
        ++reconnected.generation;
        draft.revalidate(reconnected);
        QCOMPARE(draft.text(committed), committed);
    }

    void appearanceCaptureAndPatches() {
        ColorDraft draft;
        const auto body = AppearancePart::Body, wheel = AppearancePart::Wheel;
        const auto hex = u"#123456"_s;
        QCOMPARE(appearancePart(u"body"_s), std::optional(body));
        QVERIFY(!appearancePart(u"invalid"_s));
        QVERIFY(!draft.begin({}, body));
        QVERIFY(!draft.begin(first, {}));
        QVERIFY(draft.begin(first, body));
        QVERIFY(draft.commit(first, wheel, hex).isEmpty());
        QVERIFY(draft.begin(first, body));
        QVERIFY(!draft.revalidate(second, body));
        QVERIFY(draft.commit(first, body, hex).isEmpty());
        auto changed = first;
        ++changed.incarnation;
        QVERIFY(draft.begin(first, wheel));
        QVERIFY(draft.commit(changed, wheel, hex).isEmpty());
        changed = first;
        changed.ready = false;
        QVERIFY(draft.begin(first, wheel));
        QVERIFY(draft.commit(changed, wheel, hex).isEmpty());
        QVERIFY(draft.begin(first, wheel));
        QCOMPARE(draft.commit(first, wheel, hex), (QJsonObject{{u"wheelColor"_s, hex}}));
        QVERIFY(!draft.active());
        QCOMPARE(colorPatch(body, hex), (QJsonObject{{u"bodyColor"_s, hex}}));
        QCOMPARE(accentPatch(u"wheel"_s), (QJsonObject{{u"accent"_s, u"wheel"_s}}));
        QCOMPARE(framingPatch(u"whole"_s), (QJsonObject{{u"videoFraming"_s, u"whole"_s}}));
        QCOMPARE(appIconPatch(u"neon"_s), (QJsonObject{{u"appIconStyle"_s, u"neon"_s}}));
        QVERIFY(accentPatch(hex).isEmpty());
        QVERIFY(framingPatch(hex).isEmpty());
        QVERIFY(appIconPatch(hex).isEmpty());
        QCOMPARE(setupColorName(body, u"#79c6ee"_s, u"#79C6EE"_s, {}), u"iPut Sky"_s);
        QCOMPARE(setupColorName(wheel, hex, hex, {}), u"iPut White"_s);
        QCOMPARE(setupColorName(body, u"#abcdef"_s, hex,
                                {QVariantMap{{u"hex"_s, u"#ABCDEF"_s}, {u"label"_s, u"Silver"_s}}}),
                 u"Silver"_s);
        QCOMPARE(setupColorName(wheel, u"#abcdef"_s, hex, {}), u"#abcdef"_s);
    }

    void catalogOrderAndTargets() {
        const auto check = [](ChoiceKind kind, const QStringList &keys) {
            QCOMPARE(choices(kind).size(), keys.size());
            for (int i = 0; i < keys.size(); ++i) {
                QCOMPARE(choiceKey(kind, i), keys[i]);
                QCOMPARE(choiceIndex(kind, keys[i]), i);
                QVERIFY(!choiceLabel(kind, keys[i]).isEmpty());
            }
            QVERIFY(choiceKey(kind, -1).isEmpty());
            QVERIFY(choiceKey(kind, keys.size()).isEmpty());
            QCOMPARE(choiceIndex(kind, u"invalid"_s), -1);
            QVERIFY(choiceLabel(kind, u"invalid"_s).isEmpty());
        };
        check(ChoiceKind::Folder, {u"music"_s, u"music-videos"_s, u"all"_s});
        check(ChoiceKind::Accent, {u"body"_s, u"wheel"_s});
        check(ChoiceKind::AppIcon, {u"plastic"_s, u"neon"_s, u"drawing"_s});
        check(ChoiceKind::PlugAction, {u"nothing"_s, u"open"_s, u"sync-eject"_s});
        check(ChoiceKind::Framing, {u"fill"_s, u"whole"_s});
        check(ChoiceKind::MediaView,
              {u"playlists"_s, u"artists"_s, u"albums"_s, u"songs"_s, u"music-videos"_s});
        QCOMPARE(defaultFolderKind(), u"music"_s);
        QCOMPARE(choiceIndex(ChoiceKind::Folder, u"movies"_s), -1);

        const auto a = first.path, b = second.path, c = u"/device/three"_s;
        QCOMPARE(stableDeviceOrder({b, a}, {a, b, c}), (QStringList{b, a, c}));
        QCOMPARE(stableDeviceOrder({b, a}, {a, c}), (QStringList{a, c}));
        QCOMPARE(settingsDevicePath({b, a}, {}, false), b);
        QCOMPARE(settingsDevicePath({b, a}, a, true), a);
        QVERIFY(settingsDevicePath({b, a}, {}, true).isEmpty());
        QVERIFY(settingsDevicePath({b, a}, c, true).isEmpty());
        QVERIFY(settingsDevicePath({}, {}, false).isEmpty());
        const QList<DeviceChoice> options{{b, u"Same name"_s, true}, {a, u"Same name"_s, false}};
        QCOMPARE(deviceChoiceIndex(options, a), 1);
        QCOMPARE(deviceChoiceIndex(options, c), -1);
        QCOMPARE(deviceChoicePath(options, 0), b);
        QVERIFY(deviceChoicePath(options, 1).isEmpty());
        QVERIFY(deviceChoicePath(options, -1).isEmpty());
        QVERIFY(deviceChoicePath(options, 2).isEmpty());
    }

    void catalogUsesDaemonVocabulary() {
        for (const auto &choice : choices(ChoiceKind::Folder))
            QVERIFY(iput::core::parseFolderKind(choice.key));
        for (const auto &choice : choices(ChoiceKind::Accent))
            QVERIFY(iput::daemon::validDeviceSettings(accentPatch(choice.key)));
        for (const auto &choice : choices(ChoiceKind::PlugAction))
            QVERIFY(iput::daemon::validDeviceSettings(plugActionPatch(choice.key)));
        for (const auto &choice : choices(ChoiceKind::Framing))
            QVERIFY(iput::daemon::validDeviceSettings(framingPatch(choice.key)));
        for (const auto &choice : choices(ChoiceKind::AppIcon))
            QVERIFY(iput::daemon::validAppSettings(appIconPatch(choice.key)));
        for (const auto &choice : choices(ChoiceKind::MediaView))
            QVERIFY(iput::daemon::validView(choice.key, false));
    }
};

QTEST_GUILESS_MAIN(SetupSettingsTest)
#include "setup-settings-test.moc"
