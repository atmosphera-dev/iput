# SPDX-License-Identifier: GPL-3.0-or-later
foreach(unit IN ITEMS clock logic sync presentation first_sync device_queue item_outcomes media_work_gate progress_mailbox memory_report staging_watcher background_progress stale_conversions library_files video_artwork library_artwork_fix list_order)
    add_executable(tst_daemon_${unit} tst_${unit}.cpp)
    set_target_properties(tst_daemon_${unit} PROPERTIES AUTOMOC ON)
    target_link_libraries(tst_daemon_${unit} PRIVATE iput-daemon Qt6::Test)
    if(unit STREQUAL "device_queue")
        target_link_libraries(tst_daemon_device_queue PRIVATE PkgConfig::GPOD iput-client)
        target_link_options(tst_daemon_device_queue PRIVATE "-Wl,--wrap=itdb_parse")
        target_compile_definitions(tst_daemon_device_queue PRIVATE IPUT_TEST_CLI="$<TARGET_FILE:iput>")
        add_dependencies(tst_daemon_device_queue iput)
        # Eject unmounts the mock iPod, so it must run after prepare recovery.
        set(real_device_cases volumeGateOnMockDevice remountKeepsDeviceCachesOnMockDevice prepareRecoveryOnMockDevice
            ejectReachesUdisksWithDamagedState)
        iput_add_isolated_test(NAME iput-daemon-${unit} COMMAND
            "${CMAKE_CURRENT_SOURCE_DIR}/run-device-queue-tests"
            $<TARGET_FILE:tst_daemon_${unit}> ${real_device_cases})
        add_test(NAME iput-daemon-real-device COMMAND tst_daemon_${unit} ${real_device_cases})
        set_tests_properties(iput-daemon-real-device PROPERTIES LABELS real-device RUN_SERIAL TRUE)
    elseif(unit STREQUAL "stale_conversions")
        iput_add_split_test(NAME iput-daemon-${unit} COMMAND $<TARGET_FILE:tst_daemon_${unit}>
            PART framing switchingFramingReconvertsEveryChangedVideoOnce
            PART legacy-copy reconvertsABarredLegacyCopyOnceAndUpdatesItsTrack)
    else()
        iput_add_isolated_test(NAME iput-daemon-${unit} COMMAND $<TARGET_FILE:tst_daemon_${unit}>)
    endif()
endforeach()

add_executable(tst_new_ipod_setup tst_new_ipod_setup.cpp)
set_target_properties(tst_new_ipod_setup PROPERTIES AUTOMOC ON)
target_link_libraries(tst_new_ipod_setup PRIVATE iput-daemon iput-client Qt6::Test)
target_compile_definitions(tst_new_ipod_setup PRIVATE IPUT_NEW_IPOD_CLI="$<TARGET_FILE:iput>")
add_dependencies(tst_new_ipod_setup iput)
iput_add_isolated_test(NAME iput-new-ipod-setup COMMAND $<TARGET_FILE:tst_new_ipod_setup>
    typedStates managedRetirementResetsOneTimer jobLifetime terminalReclamation acknowledgementExtendsOnlyOnce
    cachedResultSurvivesReclamationAndOwnerLoss runningJobSurvivesDeviceReplacement
    setupAdvancesQueue setupReasonTracksPrepare setupImportFollowsAttachment
    setupDefersExistingStagingScan finishDuringWork finishBeforeCheckCanStart)
add_test(NAME iput-setup-first-import COMMAND tst_new_ipod_setup firstImportAfterSetup:dbus)
set_tests_properties(iput-setup-first-import PROPERTIES LABELS real-device RUN_SERIAL TRUE)
add_test(NAME iput-setup-first-import-cli COMMAND tst_new_ipod_setup firstImportAfterSetup:cli)
set_tests_properties(iput-setup-first-import-cli PROPERTIES LABELS real-device RUN_SERIAL TRUE)
add_test(NAME iput-new-ipod-scratch COMMAND tst_new_ipod_setup scratchSetupAndFirstSync)
set_tests_properties(iput-new-ipod-scratch PROPERTIES LABELS real-device RUN_SERIAL TRUE)

add_executable(tst_daemon_library_staging tst_library_staging.cpp)
set_target_properties(tst_daemon_library_staging PROPERTIES AUTOMOC ON)
target_link_libraries(tst_daemon_library_staging PRIVATE iput-daemon Qt6::Test PkgConfig::SQLITE3)
iput_add_isolated_test(NAME iput-daemon-library-staging COMMAND
    $<TARGET_FILE:tst_daemon_library_staging>)

add_executable(tst_daemon_library_upgrade tst_library_upgrade.cpp)
set_target_properties(tst_daemon_library_upgrade PROPERTIES AUTOMOC ON)
target_link_libraries(tst_daemon_library_upgrade PRIVATE iput-daemon Qt6::Test PkgConfig::SQLITE3)
iput_add_isolated_test(NAME iput-daemon-library-upgrade COMMAND
    $<TARGET_FILE:tst_daemon_library_upgrade>)

add_library(iput-test-daemon-launch STATIC ../support/daemon-launch.cpp ../support/daemon-launch.h)
set_target_properties(iput-test-daemon-launch PROPERTIES AUTOMOC ON)
target_include_directories(iput-test-daemon-launch PUBLIC ../support)
target_link_libraries(iput-test-daemon-launch PUBLIC Qt6::DBus PRIVATE Qt6::Test iput-dbus-contract)
target_link_libraries(tst_daemon_logic PRIVATE iput-test-daemon-launch)
target_link_libraries(tst_daemon_logic PRIVATE PkgConfig::SQLITE3)
target_link_options(tst_daemon_logic PRIVATE "-Wl,--wrap=statx")
target_compile_definitions(tst_daemon_logic PRIVATE IPUT_CLI_BINARY="$<TARGET_FILE:iput>")
add_dependencies(tst_daemon_logic iput)
target_link_libraries(tst_daemon_library_staging PRIVATE iput-test-daemon-launch)
target_link_libraries(tst_daemon_library_upgrade PRIVATE iput-test-daemon-launch)

add_executable(tst_daemon_flac_audio tst_flac_audio.cpp)
set_target_properties(tst_daemon_flac_audio PROPERTIES AUTOMOC ON)
target_link_libraries(tst_daemon_flac_audio PRIVATE iput-daemon Qt6::Test
    PkgConfig::SQLITE3 iput-test-daemon-launch)
iput_add_isolated_test(NAME iput-daemon-flac-audio COMMAND
    "${CMAKE_CURRENT_SOURCE_DIR}/run-device-queue-tests"
    $<TARGET_FILE:tst_daemon_flac_audio> mockIpodSyncAndReadback)
add_test(NAME iput-flac-real-device COMMAND tst_daemon_flac_audio mockIpodSyncAndReadback)
set_tests_properties(iput-flac-real-device PROPERTIES LABELS real-device RUN_SERIAL TRUE)

iput_add_isolated_test(NAME iput-audio-format-restart COMMAND
    $<TARGET_FILE:Python3::Interpreter>
    "${PROJECT_SOURCE_DIR}/tests/vm/test-audio-format-restart.py" $<TARGET_FILE:iputd>)

add_executable(tst_daemon_profile_upgrade tst_profile_upgrade.cpp)
set_target_properties(tst_daemon_profile_upgrade PROPERTIES AUTOMOC ON)
target_link_libraries(tst_daemon_profile_upgrade PRIVATE iput-daemon Qt6::Test iput-test-daemon-launch)
target_compile_definitions(tst_daemon_profile_upgrade PRIVATE
    IPUT_UPGRADE_FIXTURES="${PROJECT_SOURCE_DIR}/tests/fixtures/profiles"
    IPUT_UPGRADE_DAEMON="$<TARGET_FILE:iputd>")
add_dependencies(tst_daemon_profile_upgrade iputd)
iput_add_isolated_test(NAME iput-daemon-profile-upgrade COMMAND
    $<TARGET_FILE:tst_daemon_profile_upgrade>)
add_executable(tst_udisks_watcher tst_udisks_watcher.cpp)
set_target_properties(tst_udisks_watcher PROPERTIES AUTOMOC ON)
target_link_libraries(tst_udisks_watcher PRIVATE iput-daemon Qt6::Test)
iput_add_isolated_test(NAME iput-udisks-watcher COMMAND
    $<TARGET_FILE:tst_udisks_watcher>)
add_executable(tst_fake_iputd tst_fake_iputd.cpp)
set_target_properties(tst_fake_iputd PROPERTIES AUTOMOC ON)
target_link_libraries(tst_fake_iputd PRIVATE iput-fake-fixture Qt6::Test)
iput_add_split_test(NAME iput-fake-iputd COMMAND $<TARGET_FILE:tst_fake_iputd>
    PART sync-and-eject syncAndEjectFollowsSync
    PART library-scan libraryScanPublishesPendingFolderAndQueuesSecondAdd)

iput_add_isolated_test(NAME iput-media-failure-reasons COMMAND
    $<TARGET_FILE:Python3::Interpreter>
    "${PROJECT_SOURCE_DIR}/tests/vm/test-media-failure-reasons.py"
    $<TARGET_FILE:iputd> $<TARGET_FILE:iput>)

iput_add_isolated_test(NAME iput-media-work-gate-stage COMMAND
    $<TARGET_FILE:Python3::Interpreter>
    "${PROJECT_SOURCE_DIR}/tests/vm/test-media-work-gate.py" $<TARGET_FILE:iputd>)

iput_add_isolated_test(NAME iput-staging-undo-restart COMMAND
    $<TARGET_FILE:Python3::Interpreter>
    "${PROJECT_SOURCE_DIR}/tests/vm/test-staging-undo-restart.py" $<TARGET_FILE:iputd>)

iput_add_isolated_test(NAME iput-staged-playlists COMMAND
    $<TARGET_FILE:Python3::Interpreter>
    "${PROJECT_SOURCE_DIR}/tests/vm/test-staged-playlists.py" $<TARGET_FILE:iputd> $<TARGET_FILE:iput>)

iput_add_isolated_test(NAME iput-library-file-actions COMMAND
    $<TARGET_FILE:Python3::Interpreter>
    "${PROJECT_SOURCE_DIR}/tests/vm/test-library-file-actions.py"
    $<TARGET_FILE:iputd> $<TARGET_FILE:iput>)
