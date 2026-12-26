// SPDX-License-Identifier: GPL-3.0-or-later
#include "choices.h"
#include "browser.h"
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
    void setupReadinessBlocksOnlyFinish() {
        SetupDraft draft;
        auto state = initial();
        state.setupBlockedReason = u"iPut is still checking this iPod. This takes a few seconds."_s;
        draft.update(state);
        QVERIFY(draft.continueEnabled());
        state.progress.observe(1);
        draft.update(state);
        QVERIFY(draft.continueEnabled());
        state.progress.observe(2);
        draft.update(state);
        QCOMPARE(draft.blockedReason(Action::Finish), u"Library folders are still loading."_s);
        state.foldersLoaded = true;
        draft.update(state);
        QCOMPARE(draft.blockedReason(Action::Finish), state.setupBlockedReason);
        QCOMPARE(draft.blockedReason(Action::Continue), state.setupBlockedReason);
        QVERIFY(!draft.continueEnabled());
        QVERIFY(draft.navigate(Action::Finish).isEmpty());
        QVERIFY(draft.navigate(Action::Continue).isEmpty());
        QVERIFY(draft.backEnabled());
        state.setupBlockedReason.clear(); // An older daemon also supplies an empty value.
        draft.update(state);
        QVERIFY(draft.continueEnabled());
        QVERIFY(!draft.navigate(Action::Finish).isEmpty());
    }

    void setupNameAndNavigation() {
        SetupDraft draft;
        auto state = initial();
        draft.update(state);
        QCOMPARE(draft.name(), state.suggestedName);
        QVERIFY(!draft.tabEnabled(0));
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
        QVERIFY(!draft.tabEnabled(1));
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

    void setupKeys() {
        const QStringList keys{u"meet"_s, u"library"_s, u"plug-in"_s};
        for (int i = 0; i < keys.size(); ++i) {
            QCOMPARE(setupStepKey(i), keys[i]);
            QCOMPARE(setupStepIndex(keys[i]), i);
        }
        QVERIFY(setupStepKey(-1).isEmpty());
        QVERIFY(setupStepKey(3).isEmpty());
        QCOMPARE(setupStepIndex(u"2"_s), -1);
        QCOMPARE(setupStepIndex(u"Plug-in"_s), -1);
    }

    void blockedReasonPrecedenceAndEnabledStates() {
        SetupDraft draft;
        auto state = initial();
        auto check = [&](Action action, const QString &reason, int index = -1) {
            QCOMPARE(draft.blockedReason(action, index), reason);
            if (action == Action::Tab)
                QCOMPARE(draft.tabEnabled(index), reason.isEmpty());
            if (action == Action::Back)
                QCOMPARE(draft.backEnabled(), reason.isEmpty());
            if (action == Action::Skip)
                QCOMPARE(draft.skipEnabled(), reason.isEmpty());
            if (action == Action::Continue)
                QCOMPARE(draft.continueEnabled(), reason.isEmpty());
            if (!reason.isEmpty())
                QVERIFY(draft.navigate(action, index).isEmpty());
        };
        draft.update(state);
        check(Action::Back, u"This is the first step."_s);
        check(Action::Skip, u"Skip is only available on the Library step."_s);
        check(Action::Tab, u"Reach this step with next first."_s, 2);
        check(Action::Tab, u"Already on this step."_s, 0);
        check(Action::Finish, u"Finish is only available on the Plug-in step."_s);
        check(Action::Next, {});
        QCOMPARE(draft.navigate(Action::Next),
                 (QJsonObject{{stepKey, 1}, {nameKey, state.suggestedName}}));
        state.pending = state.chooserBusy = true;
        state.context.ready = false;
        draft.update(state);
        check(Action::Tab, u"The iPod is not available."_s, 2);
        check(Action::Back, u"The iPod is not available."_s);
        check(Action::Continue, u"The iPod is not available."_s);
        state.context.ready = true;
        draft.update(state);
        check(Action::Tab, u"A setup change is still being saved."_s, 0);
        state.pending = false;
        draft.update(state);
        check(Action::Tab, u"Finish choosing a folder first."_s, 0);
        check(Action::Back, u"Finish choosing a folder first."_s);
        check(Action::Skip, u"Finish choosing a folder first."_s);
        check(Action::Continue, u"Finish choosing a folder first."_s);
        state.chooserBusy = false;
        state.progress.observe(1);
        draft.update(state);
        check(Action::Finish, u"Finish is only available on the Plug-in step."_s);
        check(Action::Back, {});
        check(Action::Tab, {}, 0);
        check(Action::Skip, {});
        check(Action::Continue, {});
        QCOMPARE(draft.navigate(Action::Next), (QJsonObject{{stepKey, 2}}));
        state.pending = true;
        draft.update(state);
        state.pending = false;
        state.progress.observe(2);
        draft.update(state);
        check(Action::Next, u"Use finish on the last step."_s);
        check(Action::Continue, u"Library folders are still loading."_s);
        check(Action::Finish, u"Library folders are still loading."_s);
        state.folderError = Browser::readError(Browser::State::Failed);
        QCOMPARE(state.folderError, u"Could not load this list."_s);
        draft.update(state);
        check(Action::Continue, state.folderError);
        check(Action::Finish, state.folderError);
        check(Action::Next, u"Use finish on the last step."_s);
        state.foldersLoaded = true;
        draft.update(state);
        check(Action::Continue, {});
        check(Action::Finish, {});
        QCOMPARE(draft.navigate(Action::Finish), (QJsonObject{{nameKey, state.suggestedName},
                                                              {u"plugAction"_s, u"open"_s},
                                                              {u"setupCompleted"_s, true}}));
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
        QCOMPARE(resetColorPatch(body), (QJsonObject{{u"bodyColor"_s, QJsonValue::Null}}));
        QCOMPARE(resetColorPatch(wheel), (QJsonObject{{u"wheelColor"_s, QJsonValue::Null}}));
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

    void audioFormatChoicesAndPatch() {
        QCOMPARE(choices(ChoiceKind::AudioFormat).size(), 2);
        QCOMPARE(choiceKey(ChoiceKind::AudioFormat, 0), u"aac"_s);
        QCOMPARE(choiceKey(ChoiceKind::AudioFormat, 1), u"mp3"_s);
        QCOMPARE(choiceLabel(ChoiceKind::AudioFormat, u"aac"_s), u"AAC"_s);
        QCOMPARE(choiceLabel(ChoiceKind::AudioFormat, u"mp3"_s), u"MP3"_s);
        for (const auto &option : choices(ChoiceKind::AudioFormat)) {
            const auto patch = audioFormatPatch(option.key);
            QCOMPARE(patch, (QJsonObject{{u"audioFormat"_s, option.key}}));
            QVERIFY(iput::daemon::validDeviceSettings(patch));
        }
        for (const auto &invalid : {u"flac"_s, u"AAC"_s, QString()})
            QVERIFY(audioFormatPatch(invalid).isEmpty());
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
        check(ChoiceKind::MediaView, {u"playlists"_s, u"artists"_s, u"albums"_s, u"songs"_s,
                                      u"music-videos"_s, u"files"_s});
        QCOMPARE(defaultFolderKind(), u"music"_s);
        QCOMPARE(choiceIndex(ChoiceKind::Folder, u"movies"_s), -1);
        QCOMPARE(folderKindIcon(u"music"_s), u"music"_s);
        QCOMPARE(folderKindIcon(u"music-videos"_s), u"movie"_s);
        QCOMPARE(folderKindIcon(u"all"_s), u"music-movie"_s);
        QCOMPARE(folderKindIcon(u"movies"_s), u"movie"_s);
        QVERIFY(folderKindIcon(u"invalid"_s).isEmpty());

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

    void legacyMoviesHasLabelButIsNotANewFolderChoice() {
        QCOMPARE(choiceIndex(ChoiceKind::Folder, u"movies"_s), -1);
        QCOMPARE(choiceLabel(ChoiceKind::Folder, u"movies"_s), u"Movies"_s);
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
            QCOMPARE(iput::daemon::validView(choice.key, false), !libraryOnlyView(choice.key));
        for (const auto &choice : choices(ChoiceKind::MediaView))
            QVERIFY(iput::daemon::validView(choice.key, true));
        for (const bool linked : {false, true}) {
            const auto patch = syncEjectLinkPatch(linked);
            QCOMPARE(patch, (QJsonObject{{u"linkSyncEject"_s, linked}}));
            QVERIFY(iput::daemon::validDeviceSettings(patch));
            QCOMPARE(iput::daemon::syncEjectLinked(patch), linked);
        }
    }
};

QTEST_GUILESS_MAIN(SetupSettingsTest)
#include "setup-settings-test.moc"
