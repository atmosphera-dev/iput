# SPDX-License-Identifier: GPL-3.0-or-later
find_program(DBUS_RUN_SESSION dbus-run-session REQUIRED)
find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
find_program(IPUT_CPPCHECK cppcheck REQUIRED)

function(iput_add_isolated_test)
    cmake_parse_arguments(PARSE_ARGV 0 test "" "NAME;SESSION_CONFIG" "COMMAND")
    if(NOT test_NAME OR NOT test_COMMAND OR test_UNPARSED_ARGUMENTS OR test_KEYWORDS_MISSING_VALUES)
        message(FATAL_ERROR "Expected iput_add_isolated_test(NAME name [SESSION_CONFIG file] COMMAND ...)")
    endif()
    set(tests_dir "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
    if(NOT test_SESSION_CONFIG)
        set(test_SESSION_CONFIG "${tests_dir}/test-session-bus.conf")
    endif()
    set(iput_test_bus_args "--dbus-daemon=${tests_dir}/test-bus-daemon"
        "--config-file=${test_SESSION_CONFIG}")
    # with-inputs lets scripts/affected-tests record what the test reads.
    add_test(NAME "${test_NAME}" COMMAND
        "${tests_dir}/with-inputs" "${test_NAME}" "${PROJECT_BINARY_DIR}"
        "${tests_dir}/test-env" "${PROJECT_BINARY_DIR}" "${DBUS_RUN_SESSION}" ${iput_test_bus_args} -- ${test_COMMAND})
endfunction()

# Registers a slow Qt test as several tests that can run side by side:
# iput_add_split_test(NAME name [SESSION_CONFIG file] COMMAND executable
#     PART suffix function[:data-row]... [PART ...])
# NAME-other runs every function and data row that no part names. NAME_TESTS lists all the tests.
function(iput_add_split_test)
    cmake_parse_arguments(PARSE_ARGV 0 test "" "NAME;SESSION_CONFIG;COMMAND" "")
    if(test_SESSION_CONFIG)
        list(PREPEND test_SESSION_CONFIG SESSION_CONFIG)
    endif()
    set(functions)
    set(names "${test_NAME}-other")
    set(part)
    foreach(word IN LISTS test_UNPARSED_ARGUMENTS ITEMS PART)
        if(NOT word STREQUAL "PART")
            list(APPEND part "${word}")
        elseif(part)
            list(POP_FRONT part suffix)
            iput_add_isolated_test(NAME "${test_NAME}-${suffix}" ${test_SESSION_CONFIG} COMMAND "${test_COMMAND}" ${part})
            list(APPEND functions ${part})
            list(APPEND names "${test_NAME}-${suffix}")
            set(part)
        endif()
    endforeach()
    iput_add_isolated_test(NAME "${test_NAME}-other" ${test_SESSION_CONFIG} COMMAND
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/run-other-functions" "${test_COMMAND}" ${functions})
    set(${test_NAME}_TESTS "${names}" PARENT_SCOPE)
endfunction()
iput_add_isolated_test(NAME run-other-functions-self-test COMMAND
    "${CMAKE_CURRENT_SOURCE_DIR}/run-other-functions" --self-test)

function(add_iput_core_executable unit)
    add_executable(tst_${unit} tst_${unit}.cpp)
    set_target_properties(tst_${unit} PROPERTIES AUTOMOC ON)
    target_link_libraries(tst_${unit} PRIVATE iput-core Qt6::Test)
endfunction()

function(add_iput_core_test unit)
    add_iput_core_executable(${unit})
    iput_add_isolated_test(NAME iput-${unit} COMMAND $<TARGET_FILE:tst_${unit}>)
endfunction()

add_iput_core_test(media_kind)
add_iput_core_test(music_video)
add_iput_core_test(artwork)
add_iput_core_test(framing)
add_iput_core_test(encode_recipe)
add_iput_core_test(compatibility)
add_iput_core_test(media_failure)
add_iput_core_test(staging_path)
add_iput_core_test(staging_playlist)
add_iput_core_test(planner)
add_iput_core_test(plug_action)
add_iput_core_test(device_look)
add_iput_core_test(battery)
add_iput_core_test(m3u8)
add_iput_core_test(bounded_read)
add_iput_core_test(scsi_sysinfo)
add_iput_core_test(device_identity)
add_iput_core_test(media_generation)
add_iput_core_test(backup)
add_iput_core_test(gpod_roundtrip)
add_iput_core_test(new_ipod)
add_iput_core_test(play_history)
target_link_libraries(tst_play_history PRIVATE PkgConfig::SQLITE3)
add_iput_core_test(play_counts)
add_iput_core_test(ipod_clock)
target_link_libraries(tst_play_counts PRIVATE PkgConfig::GPOD PkgConfig::SQLITE3)

foreach(unit IN ITEMS ipod_clock_command ipod_clock_helper)
    add_executable(tst_${unit} tst_${unit}.cpp)
    set_target_properties(tst_${unit} PROPERTIES AUTOMOC ON)
    target_link_libraries(tst_${unit} PRIVATE iput-clock-helper Qt6::Test)
    iput_add_isolated_test(NAME iput-${unit} COMMAND $<TARGET_FILE:tst_${unit}>)
endforeach()
add_dependencies(tst_ipod_clock_helper iput-set-ipod-clock)
target_compile_definitions(tst_ipod_clock_helper PRIVATE
    IPUT_CLOCK_HELPER_BINARY="$<TARGET_FILE:iput-set-ipod-clock>"
    IPUT_CLOCK_HELPER_POLICY="${PROJECT_BINARY_DIR}/data/io.github.alexindigo.iput.set-ipod-clock.policy"
    IPUT_CLOCK_HELPER_INSTALL="${CMAKE_INSTALL_FULL_LIBEXECDIR}/iput/iput-set-ipod-clock")

add_executable(tst_accent_colors colors/tst_accent_colors.cpp)
set_target_properties(tst_accent_colors PROPERTIES AUTOMOC ON)
target_link_libraries(tst_accent_colors PRIVATE iput-colors Qt6::Test)
iput_add_isolated_test(NAME iput-accent-colors COMMAND $<TARGET_FILE:tst_accent_colors>)

add_test(NAME test-bus-isolation COMMAND "${CMAKE_COMMAND}"
    "-DTESTS_DIR=${CMAKE_CURRENT_SOURCE_DIR}" "-DBUILD_DIR=${PROJECT_BINARY_DIR}"
    "-DCTEST=${CMAKE_CTEST_COMMAND}" -P "${CMAKE_CURRENT_SOURCE_DIR}/check-test-bus-isolation.cmake")
foreach(check IN ITEMS test-daemon-readiness test-daemon-readiness-self-test)
    set(args)
    if(check STREQUAL "test-daemon-readiness-self-test")
        list(APPEND args --self-test)
    endif()
    iput_add_isolated_test(NAME "${check}" COMMAND $<TARGET_FILE:Python3::Interpreter>
        "${CMAKE_CURRENT_SOURCE_DIR}/check-daemon-readiness.py" "${CMAKE_CURRENT_SOURCE_DIR}" ${args})
endforeach()
foreach(check IN ITEMS test-dbus-names test-dbus-names-self-test)
    set(args)
    if(check STREQUAL "test-dbus-names-self-test")
        list(APPEND args --self-test)
    endif()
    iput_add_isolated_test(NAME "${check}" COMMAND $<TARGET_FILE:Python3::Interpreter>
        "${CMAKE_CURRENT_SOURCE_DIR}/check-dbus-names.py" "${PROJECT_SOURCE_DIR}" ${args})
endforeach()
iput_add_isolated_test(NAME check-one-pass-io COMMAND $<TARGET_FILE:Python3::Interpreter>
    "${CMAKE_CURRENT_SOURCE_DIR}/check-one-pass-io.py" "${PROJECT_SOURCE_DIR}")
iput_add_isolated_test(NAME check-one-pass-io-self-test COMMAND $<TARGET_FILE:Python3::Interpreter>
    "${CMAKE_CURRENT_SOURCE_DIR}/check-one-pass-io.py" "${PROJECT_SOURCE_DIR}" --self-test)
iput_add_isolated_test(NAME affected-tests-self-test COMMAND $<TARGET_FILE:Python3::Interpreter>
    "${CMAKE_CURRENT_SOURCE_DIR}/check-affected-tests.py" "${PROJECT_SOURCE_DIR}/scripts/affected-tests"
    "${PROJECT_BINARY_DIR}")
foreach(check IN ITEMS unused-functions unused-functions-self-test)
    set(args)
    if(check STREQUAL "unused-functions-self-test")
        list(APPEND args --self-test)
    endif()
    iput_add_isolated_test(NAME "${check}" COMMAND $<TARGET_FILE:Python3::Interpreter>
        "${CMAKE_CURRENT_SOURCE_DIR}/check-unused-functions.py" "${PROJECT_SOURCE_DIR}" ${args})
endforeach()
iput_add_isolated_test(NAME test-bus-activation COMMAND
    "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_SOURCE_DIR}/check-test-bus-activation.cmake")
add_test(NAME test-bus-long-paths COMMAND "${CMAKE_COMMAND}"
    "-DDBUS_RUN_SESSION=${DBUS_RUN_SESSION}" "-DBUILD_DIR=${PROJECT_BINARY_DIR}"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/check-test-bus-long-paths.cmake")
add_test(NAME test-bus-special-paths COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/check-test-bus-special-paths"
    "${PROJECT_BINARY_DIR}" "${DBUS_RUN_SESSION}")

if(IPUT_BUILD_APP)
    # Theme.qml is the single source of the app font family; tests read it from there.
    set(theme_qml "${PROJECT_SOURCE_DIR}/app/qml/Theme.qml")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${theme_qml}")
    file(STRINGS "${theme_qml}" font_line REGEX "property string fontFamily:")
    if(NOT font_line MATCHES "fontFamily: \"([^\"]+)\"")
        message(FATAL_ERROR "Theme.qml does not name fontFamily")
    endif()
    set(IPUT_APP_FONT_FAMILY "${CMAKE_MATCH_1}")
    set(IPUT_APP_FONT_PACKAGE ttf-liberation) # Arch package; packaging/arch/PKGBUILD depends on it
    add_library(iput-qml-warnings STATIC support/qml-warnings.cpp support/app-font.cpp)
    target_compile_definitions(iput-qml-warnings PRIVATE
        IPUT_APP_FONT_FAMILY="${IPUT_APP_FONT_FAMILY}" IPUT_APP_FONT_PACKAGE="${IPUT_APP_FONT_PACKAGE}")
    # Gui stays private: QTEST_MAIN would otherwise start a GUI app in non-GUI tests.
    target_link_libraries(iput-qml-warnings PUBLIC Qt6::Core PRIVATE Qt6::Gui)
    target_include_directories(iput-qml-warnings PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/support")
    add_library(iput-qml-warning-test STATIC support/qml-warning-test.h)
    set_target_properties(iput-qml-warning-test PROPERTIES AUTOMOC ON)
    target_link_libraries(iput-qml-warning-test PUBLIC iput-qml-warnings Qt6::Test)

    set(cold_load_warnings "${CMAKE_CURRENT_SOURCE_DIR}/support/cold-load-qml-warnings.cpp")
    target_sources(iput-app PRIVATE "${cold_load_warnings}")
    target_link_libraries(iput-app PRIVATE iput-qml-warnings)

    add_executable(tst_qml_warnings support/tst_qml_warnings.cpp "${cold_load_warnings}")
    set_target_properties(tst_qml_warnings PROPERTIES AUTOMOC ON)
    target_compile_definitions(tst_qml_warnings PRIVATE
        IPUT_DEAD_CONNECTION="${CMAKE_CURRENT_SOURCE_DIR}/support/DeadConnection.qml")
    target_link_libraries(tst_qml_warnings PRIVATE iput-qml-warning-test Qt6::Quick)
    iput_add_isolated_test(NAME iput-qml-warnings-self-test COMMAND bash
        "${CMAKE_CURRENT_SOURCE_DIR}/support/check-qml-warnings" $<TARGET_FILE:tst_qml_warnings>)
    set_tests_properties(iput-qml-warnings-self-test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(tst_accent_bridge colors/tst_accent_bridge.cpp
        ../app/bridge/accent-bridge.cpp ../app/bridge/accent-bridge.h)
    set_target_properties(tst_accent_bridge PROPERTIES AUTOMOC ON)
    target_include_directories(tst_accent_bridge PRIVATE "${PROJECT_SOURCE_DIR}/app/bridge")
    target_link_libraries(tst_accent_bridge PRIVATE iput-colors Qt6::Quick Qt6::Test)
    iput_add_isolated_test(NAME iput-accent-bridge COMMAND $<TARGET_FILE:tst_accent_bridge>)
    set_tests_properties(iput-accent-bridge PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(tst_app_icon tst_app_icon.cpp ../app/app-icon.h ../app/app-icon.cpp)
    set_target_properties(tst_app_icon PROPERTIES AUTOMOC ON)
    target_include_directories(tst_app_icon PRIVATE "${PROJECT_SOURCE_DIR}/app" "${PROJECT_BINARY_DIR}/app")
    target_compile_definitions(tst_app_icon PRIVATE IPUT_TEST_DESKTOP_ENTRY="${PROJECT_BINARY_DIR}/app/${IPUT_APP_ID}.desktop")
    target_link_libraries(tst_app_icon PRIVATE iput-dbus-contract Qt6::DBus Qt6::Quick Qt6::Test)
    qt_add_resources(tst_app_icon app-icons PREFIX /iput/icons BASE "${PROJECT_SOURCE_DIR}/app/icons"
        FILES ${IPUT_APP_ICON_FILES})
    iput_add_isolated_test(NAME iput-app-icon COMMAND $<TARGET_FILE:tst_app_icon>)

    pkg_check_modules(IPUT_TEST_LIBAV REQUIRED IMPORTED_TARGET libavcodec libavutil libswscale)
    pkg_check_modules(IPUT_TEST_SDL2 REQUIRED IMPORTED_TARGET sdl2)
    add_executable(tst_av_buffers tst_av_buffers.cpp)
    set_target_properties(tst_av_buffers PROPERTIES AUTOMOC ON)
    target_link_libraries(tst_av_buffers PRIVATE iput-playback PkgConfig::IPUT_TEST_LIBAV Qt6::Test)
    iput_add_isolated_test(NAME iput-av-buffers COMMAND $<TARGET_FILE:tst_av_buffers>)

    add_executable(tst_av_owners tst_av_owners.cpp)
    set_target_properties(tst_av_owners PROPERTIES AUTOMOC ON)
    target_link_libraries(tst_av_owners PRIVATE iput-playback PkgConfig::IPUT_TEST_LIBAV
        PkgConfig::IPUT_TEST_SDL2 Qt6::Test)
    iput_add_isolated_test(NAME iput-av-owners COMMAND $<TARGET_FILE:tst_av_owners>)

    add_executable(tst_worker_supervisor tst_worker_supervisor.cpp)
    set_target_properties(tst_worker_supervisor PROPERTIES AUTOMOC ON)
    target_link_libraries(tst_worker_supervisor PRIVATE iput-playback Qt6::Test)
    iput_add_isolated_test(NAME iput-worker-supervisor COMMAND
        $<TARGET_FILE:tst_worker_supervisor>)

    iput_add_isolated_test(NAME check-preview-ffmpeg-writes COMMAND
        "${CMAKE_COMMAND}" "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/check-preview-ffmpeg-writes.cmake")
    iput_add_isolated_test(NAME check-preview-raii COMMAND
        "${CMAKE_COMMAND}" "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/check-preview-raii.cmake")
    iput_add_isolated_test(NAME check-preview-no-detach COMMAND
        "${CMAKE_COMMAND}" "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/check-preview-no-detach.cmake")
    add_test(NAME check-preview-no-detach-self-test COMMAND "${CMAKE_COMMAND}"
        "-DFIXTURE_DIR=${CMAKE_CURRENT_BINARY_DIR}/no-detach-fixtures"
        "-DCHECKER=${CMAKE_CURRENT_SOURCE_DIR}/check-preview-no-detach.cmake"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/check-preview-no-detach-test.cmake")
    add_test(NAME check-preview-raii-self-test COMMAND "${CMAKE_COMMAND}"
        "-DFIXTURE_DIR=${CMAKE_CURRENT_BINARY_DIR}/raii-fixtures"
        "-DCHECKER=${CMAKE_CURRENT_SOURCE_DIR}/check-preview-raii.cmake"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/check-preview-raii-test.cmake")

    add_executable(tst_scaled_frame_bounds tst_scaled_frame_bounds.cpp)
    set_target_properties(tst_scaled_frame_bounds PROPERTIES AUTOMOC ON)
    target_link_libraries(tst_scaled_frame_bounds PRIVATE iput-playback
        PkgConfig::IPUT_TEST_LIBAV Qt6::Test)
    iput_add_isolated_test(NAME iput-scaled-frame-bounds COMMAND
        $<TARGET_FILE:tst_scaled_frame_bounds>)
    set_tests_properties(iput-scaled-frame-bounds PROPERTIES TIMEOUT 300)

    add_executable(tst_preview_570_autoplay tst_preview_570_autoplay.cpp)
    set_target_properties(tst_preview_570_autoplay PROPERTIES AUTOMOC ON)
    target_include_directories(tst_preview_570_autoplay PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(tst_preview_570_autoplay PRIVATE iput-playback Qt6::Test)
    iput_add_isolated_test(NAME iput-preview-570-autoplay COMMAND
        $<TARGET_FILE:tst_preview_570_autoplay>)
    set_tests_properties(iput-preview-570-autoplay PROPERTIES TIMEOUT 120
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SDL_AUDIODRIVER=dummy")

    add_executable(tst_preview_source_order tst_preview_source_order.cpp)
    set_target_properties(tst_preview_source_order PROPERTIES AUTOMOC ON)
    target_include_directories(tst_preview_source_order PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(tst_preview_source_order PRIVATE iput-playback Qt6::Test)
    iput_add_isolated_test(NAME iput-preview-source-order COMMAND
        $<TARGET_FILE:tst_preview_source_order>)
    set_tests_properties(iput-preview-source-order PROPERTIES TIMEOUT 120
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SDL_AUDIODRIVER=dummy")

    add_executable(tst_video_surface_handoff tst_video_surface_handoff.cpp
        ../app/preview/video-surface.cpp)
    set_target_properties(tst_video_surface_handoff PROPERTIES AUTOMOC ON)
    target_include_directories(tst_video_surface_handoff PRIVATE
        "${PROJECT_SOURCE_DIR}/app/bridge" "${PROJECT_SOURCE_DIR}/app/preview")
    target_link_libraries(tst_video_surface_handoff PRIVATE iput-app-test-bridge Qt6::Test)
    iput_add_isolated_test(NAME iput-video-surface-handoff COMMAND
        $<TARGET_FILE:tst_video_surface_handoff>)
    set_tests_properties(iput-video-surface-handoff PROPERTIES TIMEOUT 60
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(tst_preview_player tst_preview_player.cpp ../app/preview/video-surface.cpp)
    set_target_properties(tst_preview_player PROPERTIES AUTOMOC ON)
    target_include_directories(tst_preview_player PRIVATE "${PROJECT_SOURCE_DIR}/app/bridge" "${PROJECT_SOURCE_DIR}/app/preview")
    target_link_libraries(tst_preview_player PRIVATE iput-app-test-bridge iput-fake-fixture Qt6::Test)
    set(preview_bus "${CMAKE_CURRENT_SOURCE_DIR}/preview-test-bus.conf")
    # Audio transport tests run with dummy output.
    iput_add_split_test(NAME iput-preview-player-dummy SESSION_CONFIG "${preview_bus}"
        COMMAND $<TARGET_FILE:tst_preview_player>
        PART video-end videoEofTransitions:natural videoEofTransitions:exact-end
            videoEofTransitions:paused-exact-end videoEofTransitions:last-gop
            videoEofTransitions:video-tail
        PART after-video-end videoEofTransitions:replay videoEofTransitions:infinity
            videoEofTransitions:autoplay videoEofTransitions:seek-after-drain
        PART streams midStreamReconfigure audioFirstVideo blockedReadCanBeAbandoned
        PART queue decodeAudio playbackEndedOnlyAtEof autoplayQueue eofAfterContextLoss browserPreview)
    # The invalid driver lane proves the intentional failure/degradation, not silent song playback.
    iput_add_isolated_test(NAME iput-preview-player-no-audio-device SESSION_CONFIG "${preview_bus}"
        COMMAND $<TARGET_FILE:tst_preview_player> missingAudioOutput decodeVideo)
    foreach(backend IN ITEMS dummy no-audio-device)
        set(names iput-preview-player-${backend})
        if(backend STREQUAL "dummy")
            set(names ${iput-preview-player-dummy_TESTS})
        endif()
        set_tests_properties(${names} PROPERTIES TIMEOUT 60 ENVIRONMENT
            "IPUT_PREVIEW_TEST_BUS=1;QT_QPA_PLATFORM=offscreen;SDL_AUDIODRIVER=${backend}")
    endforeach()
    # They play in real time, and have timed out under a trace on a busy machine.
    set_tests_properties(${iput-preview-player-dummy_TESTS} PROPERTIES LABELS untraced)

    set(app_dir "${PROJECT_SOURCE_DIR}/app")
    set(app_bridge "${app_dir}/bridge")
    add_executable(tst_playlist_draft tst_playlist_draft.cpp
        "${app_bridge}/playlist-draft.cpp" "${app_bridge}/playlist-draft.h")
    set_target_properties(tst_playlist_draft PROPERTIES AUTOMOC ON)
    target_include_directories(tst_playlist_draft PRIVATE "${app_bridge}")
    target_link_libraries(tst_playlist_draft PRIVATE iput-client Qt6::Quick Qt6::Test)
    iput_add_isolated_test(NAME iput-playlist-draft COMMAND $<TARGET_FILE:tst_playlist_draft>)
    add_library(iput-app-test-bridge STATIC
        "${app_bridge}/app-session.cpp" "${app_bridge}/app-session.h"
        "${app_bridge}/device-handle.cpp" "${app_bridge}/device-handle.h"
        "${app_bridge}/browser-model.cpp" "${app_bridge}/browser-model.h"
        "${app_bridge}/draft-bridge.cpp" "${app_bridge}/draft-bridge.h"
        "${app_bridge}/playlist-draft.cpp" "${app_bridge}/playlist-draft.h"
        "${app_bridge}/chooser-bridge.cpp" "${app_bridge}/chooser-bridge.h"
        "${app_bridge}/settings-bridge.cpp" "${app_bridge}/settings-bridge.h"
        "${app_bridge}/accent-bridge.cpp" "${app_bridge}/accent-bridge.h"
        "${app_bridge}/preview-player.h" "${app_bridge}/preview-player.cpp"
        "${app_bridge}/file-manager-reveal.h" "${app_bridge}/file-manager-reveal.cpp"
        "${app_dir}/portal-chooser.cpp" "${app_dir}/portal-chooser.h")
    set_target_properties(iput-app-test-bridge PROPERTIES AUTOMOC ON)
    target_include_directories(iput-app-test-bridge PUBLIC "${app_dir}" "${app_bridge}"
        "${PROJECT_BINARY_DIR}/app")
    target_link_libraries(iput-app-test-bridge PUBLIC iput-client iput-playback Qt6::Quick PRIVATE iput-colors)

    add_executable(tst_playlist_editor tst_playlist_editor.cpp ../app/app-icon.cpp
        ../app/preview/video-surface.cpp ../app/bridge/device-artwork.cpp)
    qt_add_resources(tst_playlist_editor playlist-editor-assets PREFIX /iput BASE "${app_dir}"
        FILES ${IPUT_APP_ASSET_FILES})
    qt_add_resources(tst_playlist_editor playlist-editor-icons PREFIX /iput/icons
        BASE "${app_dir}/icons" FILES ${IPUT_APP_ICON_FILES})
    set_target_properties(tst_playlist_editor PROPERTIES AUTOMOC ON)
    target_include_directories(tst_playlist_editor PRIVATE "${app_dir}/preview" "${PROJECT_BINARY_DIR}/app")
    target_compile_definitions(tst_playlist_editor PRIVATE IPUT_QML_BUILD="${PROJECT_BINARY_DIR}")
    target_link_libraries(tst_playlist_editor PRIVATE iput-app-test-bridge iput-fake-fixture
        iput-dbus-contract iput-qml-warning-test Qt6::Test)
    add_dependencies(tst_playlist_editor iput-app)
    iput_add_isolated_test(NAME iput-playlist-editor COMMAND $<TARGET_FILE:tst_playlist_editor>)
    set_tests_properties(iput-playlist-editor PROPERTIES TIMEOUT 120
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_SCALE_FACTOR=1;SDL_AUDIODRIVER=dummy")

    add_executable(tst_file_manager_reveal tst_file_manager_reveal.cpp)
    set_target_properties(tst_file_manager_reveal PROPERTIES AUTOMOC ON)
    target_link_libraries(tst_file_manager_reveal PRIVATE iput-app-test-bridge Qt6::Test)
    iput_add_isolated_test(NAME iput-file-manager-reveal
        COMMAND $<TARGET_FILE:tst_file_manager_reveal>)
    set_tests_properties(iput-file-manager-reveal PROPERTIES TIMEOUT 30
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(tst_portal_chooser tst_portal_chooser.cpp)
    set_target_properties(tst_portal_chooser PROPERTIES AUTOMOC ON)
    target_link_libraries(tst_portal_chooser PRIVATE iput-app-test-bridge iput-fake-fixture Qt6::Test)
    iput_add_isolated_test(NAME iput-portal-chooser COMMAND $<TARGET_FILE:tst_portal_chooser>)
    set_tests_properties(iput-portal-chooser PROPERTIES TIMEOUT 30)

    foreach(state IN ITEMS idle syncing disconnected backup first-sync null wizard failed-import scanning-library
            first-import first-import-off first-import-long first-import-long-off)
        iput_add_isolated_test(NAME iput-app-cold-load-${state}
            COMMAND bash
                "${CMAKE_CURRENT_SOURCE_DIR}/app-cold-load"
                $<TARGET_FILE:iput-app> "${IPUT_APP_ID}" $<TARGET_FILE:fake-iputd> --state ${state})
        set_tests_properties(iput-app-cold-load-${state} PROPERTIES TIMEOUT 30)
    endforeach()
    set_tests_properties(iput-app-cold-load-idle PROPERTIES ENVIRONMENT "IPUT_CHECK_LIVE_ICON=1")

    add_executable(tst_sync_eject_focus tst_sync_eject_focus.cpp ../app/preview/video-surface.cpp
        ../app/app-icon.cpp ../app/app-icon.h
        ../app/bridge/device-artwork.cpp ../app/bridge/device-artwork.h)
    qt_add_resources(tst_sync_eject_focus app-assets PREFIX /iput BASE "${app_dir}"
        FILES ${IPUT_APP_ASSET_FILES})
    qt_add_resources(tst_sync_eject_focus app-icons PREFIX /iput/icons BASE "${app_dir}/icons"
        FILES ${IPUT_APP_ICON_FILES})
    set_target_properties(tst_sync_eject_focus PROPERTIES AUTOMOC ON)
    target_include_directories(tst_sync_eject_focus PRIVATE "${app_dir}/preview")
    target_compile_definitions(tst_sync_eject_focus PRIVATE
        IPUT_QML_BUILD="${PROJECT_BINARY_DIR}")
    target_link_libraries(tst_sync_eject_focus PRIVATE iput-app-test-bridge iput-fake-fixture Qt6::Test)
    add_dependencies(tst_sync_eject_focus iput-app)
    iput_add_split_test(NAME iput-app-sync-eject-focus COMMAND $<TARGET_FILE:tst_sync_eject_focus>
        PART lists choiceLineGlyphs libraryMenusRestoreFocusAndPickRegistryViews
            browseListRestoresScrollAndCurrentRow libraryRowRevealsActionsWithoutMovingMeasures
            rowSubtitleUsesTheWholeTextColumn naturalWidthTextIsNotElided
            libraryLongSubtitleLeavesRoomForPathAtMinimumWidth
            libraryFolderMenusTraceCatalogChoicesToTheirIntents
        PART first-import firstImportDialogLifetime firstImportDialogStarts
            firstImportNeverCoversWizard firstImportWindowCloseMeansLater
            firstImportQueuesOtherDevices)
    set_tests_properties(${iput-app-sync-eject-focus_TESTS} PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_SCALE_FACTOR=1")
    # The SVG edge test also runs at device pixel ratio 2.
    iput_add_isolated_test(NAME iput-app-svg-edges-dpr2
        COMMAND $<TARGET_FILE:tst_sync_eject_focus> headerArtEdgesAreAntialiased)
    set_tests_properties(iput-app-svg-edges-dpr2 PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_SCALE_FACTOR=2")

    add_executable(tst_library_folders tst_library_folders.cpp ../app/app-icon.cpp ../app/app-icon.h
        ../app/bridge/device-artwork.cpp ../app/bridge/device-artwork.h)
    qt_add_resources(tst_library_folders app-assets PREFIX /iput BASE "${app_dir}"
        FILES ${IPUT_APP_ASSET_FILES})
    qt_add_resources(tst_library_folders app-icons PREFIX /iput/icons BASE "${app_dir}/icons"
        FILES ${IPUT_APP_ICON_FILES})
    set_target_properties(tst_library_folders PROPERTIES AUTOMOC ON)
    target_include_directories(tst_library_folders PRIVATE "${PROJECT_BINARY_DIR}/app")
    target_compile_definitions(tst_library_folders PRIVATE IPUT_QML_BUILD="${PROJECT_BINARY_DIR}")
    find_package(Qt6 6.8 REQUIRED COMPONENTS QuickTest)
    add_executable(tst_audio_format_settings tst_audio_format_settings.cpp
        ../app/app-icon.cpp ../app/preview/video-surface.cpp ../app/bridge/device-artwork.cpp)
    qt_add_resources(tst_audio_format_settings audio-format-assets PREFIX /iput BASE "${app_dir}"
        FILES ${IPUT_APP_ASSET_FILES})
    qt_add_resources(tst_audio_format_settings audio-format-icons PREFIX /iput/icons
        BASE "${app_dir}/icons" FILES ${IPUT_APP_ICON_FILES})
    set_target_properties(tst_audio_format_settings PROPERTIES AUTOMOC ON)
    target_include_directories(tst_audio_format_settings PRIVATE "${app_dir}/preview")
    target_compile_definitions(tst_audio_format_settings PRIVATE IPUT_QML_BUILD="${PROJECT_BINARY_DIR}")
    target_link_libraries(tst_audio_format_settings PRIVATE iput-app-test-bridge iput-fake-fixture
        iput-qml-warning-test Qt6::QuickTest Qt6::Test)
    add_dependencies(tst_audio_format_settings iput-app)
    iput_add_isolated_test(NAME iput-audio-format-settings COMMAND $<TARGET_FILE:tst_audio_format_settings>
        settingsCaptures)
    iput_add_isolated_test(NAME iput-audio-format-app-daemon COMMAND
        $<TARGET_FILE:Python3::Interpreter> "${PROJECT_SOURCE_DIR}/tests/vm/test-audio-format-clients.py"
        $<TARGET_FILE:iputd> $<TARGET_FILE:iput> $<TARGET_FILE:tst_audio_format_settings>)
    set_tests_properties(iput-audio-format-settings iput-audio-format-app-daemon PROPERTIES TIMEOUT 120
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_SCALE_FACTOR=1;SDL_AUDIODRIVER=dummy")
    target_link_libraries(tst_library_folders PRIVATE iput-app-test-bridge iput-fake-fixture
        iput-dbus-contract Qt6::DBus Qt6::Test Qt6::QuickTest)
    add_dependencies(tst_library_folders iput-app)
    iput_add_isolated_test(NAME iput-library-folders COMMAND $<TARGET_FILE:tst_library_folders>)
    set_tests_properties(iput-library-folders PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_SCALE_FACTOR=1")

    add_executable(tst_play_sorts tst_play_sorts.cpp ../app/app-icon.cpp
        ../app/preview/video-surface.cpp ../app/bridge/device-artwork.cpp)
    qt_add_resources(tst_play_sorts play-sort-assets PREFIX /iput BASE "${app_dir}"
        FILES ${IPUT_APP_ASSET_FILES})
    qt_add_resources(tst_play_sorts play-sort-icons PREFIX /iput/icons BASE "${app_dir}/icons"
        FILES ${IPUT_APP_ICON_FILES})
    set_target_properties(tst_play_sorts PROPERTIES AUTOMOC ON)
    target_include_directories(tst_play_sorts PRIVATE "${app_dir}/preview" "${PROJECT_BINARY_DIR}/app")
    target_compile_definitions(tst_play_sorts PRIVATE IPUT_QML_BUILD="${PROJECT_BINARY_DIR}"
        IPUT_PLAY_SORT_SERVICE="$<TARGET_FILE:iputd>")
    target_link_libraries(tst_play_sorts PRIVATE iput-app-test-bridge iput-fake-fixture
        iput-dbus-contract iput-qml-warning-test iput-test-daemon-launch Qt6::Test)
    add_dependencies(tst_play_sorts iput-app iputd)
    iput_add_isolated_test(NAME iput-play-sorts COMMAND $<TARGET_FILE:tst_play_sorts>)
    set_tests_properties(iput-play-sorts PROPERTIES TIMEOUT 120
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_SCALE_FACTOR=1;SDL_AUDIODRIVER=dummy")

    add_executable(tst_files_view tst_files_view.cpp ../app/app-icon.cpp
        ../app/preview/video-surface.cpp ../app/bridge/device-artwork.cpp)
    qt_add_resources(tst_files_view files-view-assets PREFIX /iput BASE "${app_dir}"
        FILES ${IPUT_APP_ASSET_FILES})
    qt_add_resources(tst_files_view files-view-icons PREFIX /iput/icons
        BASE "${app_dir}/icons" FILES ${IPUT_APP_ICON_FILES})
    set_target_properties(tst_files_view PROPERTIES AUTOMOC ON)
    target_include_directories(tst_files_view PRIVATE "${app_dir}/preview" "${PROJECT_BINARY_DIR}/app")
    target_compile_definitions(tst_files_view PRIVATE IPUT_QML_BUILD="${PROJECT_BINARY_DIR}")
    target_link_libraries(tst_files_view PRIVATE iput-app-test-bridge iput-fake-fixture
        iput-dbus-contract iput-qml-warning-test Qt6::Test)
    add_dependencies(tst_files_view iput-app)
    iput_add_split_test(NAME iput-files-view COMMAND $<TARGET_FILE:tst_files_view>
        PART reload reloadKeepsTheFocusedControlOfAFile reloadFollowsTheRowOrReturnsToTheList
        PART reload-covers reloadKeepsTheFocusedControlOfACoverRow
            reloadWithoutTheControlStaysOnItsCoverRow reloadGivesFocusBackOnlyToACertainRow
        PART play playButtonIsAlwaysThereForMedia playButtonStartsAndPausesThePreview
            playButtonExplainsWhyAFileCannotBePlayed)
    set_tests_properties(${iput-files-view_TESTS} PROPERTIES TIMEOUT 120
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_SCALE_FACTOR=1;SDL_AUDIODRIVER=dummy")

    add_executable(tst_choice_menus tst_choice_menus.cpp ../app/app-icon.cpp
        ../app/preview/video-surface.cpp ../app/bridge/device-artwork.cpp)
    qt_add_resources(tst_choice_menus app-assets PREFIX /iput BASE "${app_dir}"
        FILES ${IPUT_APP_ASSET_FILES})
    qt_add_resources(tst_choice_menus app-icons PREFIX /iput/icons BASE "${app_dir}/icons"
        FILES ${IPUT_APP_ICON_FILES})
    set_target_properties(tst_choice_menus PROPERTIES AUTOMOC ON)
    target_include_directories(tst_choice_menus PRIVATE "${app_dir}/preview" "${PROJECT_BINARY_DIR}/app")
    target_compile_definitions(tst_choice_menus PRIVATE
        IPUT_QML_BUILD="${PROJECT_BINARY_DIR}" IPUT_APP_SOURCE="${app_dir}")
    target_link_libraries(tst_choice_menus PRIVATE iput-app-test-bridge iput-fake-fixture
        iput-dbus-contract Qt6::Test)
    add_dependencies(tst_choice_menus iput-app)
    iput_add_isolated_test(NAME iput-choice-menus COMMAND $<TARGET_FILE:tst_choice_menus>)
    set_tests_properties(iput-choice-menus PROPERTIES TIMEOUT 120
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_SCALE_FACTOR=1;SDL_AUDIODRIVER=dummy")

    find_package(Qt6 REQUIRED COMPONENTS QmlPrivate)
    add_executable(tst_no_truncation tst_no_truncation.cpp ../app/app-icon.cpp
        ../app/preview/video-surface.cpp ../app/bridge/device-artwork.cpp)
    qt_add_resources(tst_no_truncation no-truncation-assets PREFIX /iput BASE "${app_dir}"
        FILES ${IPUT_APP_ASSET_FILES})
    qt_add_resources(tst_no_truncation no-truncation-icons PREFIX /iput/icons
        BASE "${PROJECT_SOURCE_DIR}/app/icons" FILES ${IPUT_APP_ICON_FILES})
    set_target_properties(tst_no_truncation PROPERTIES AUTOMOC ON)
    target_include_directories(tst_no_truncation PRIVATE "${app_dir}/preview"
        "${PROJECT_BINARY_DIR}/app")
    target_compile_definitions(tst_no_truncation PRIVATE IPUT_QML_BUILD="${PROJECT_BINARY_DIR}")
    target_link_libraries(tst_no_truncation PRIVATE iput-app-test-bridge iput-fake-fixture
        iput-dbus-contract Qt6::QmlPrivate Qt6::QuickTest Qt6::Test)
    add_dependencies(tst_no_truncation iput-app)
    iput_add_split_test(NAME iput-no-truncation COMMAND $<TARGET_FILE:tst_no_truncation>
        PART device-and-settings deviceIdleAndSettings
        PART syncing syncing wizard
        PART needs-attention needsAttention
        PART music libraryMusic
        PART music-minimum libraryMusicAtMinimum
        PART music-videos libraryMusicVideos
        PART music-videos-minimum libraryMusicVideosAtMinimum
        PART files libraryFiles
        PART files-minimum libraryFilesAtMinimum
        PART scoped libraryScoped)
    set_tests_properties(${iput-no-truncation_TESTS} PROPERTIES TIMEOUT 300
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_SCALE_FACTOR=1;SDL_AUDIODRIVER=dummy")

    add_executable(tst_app_switch tst_app_switch.cpp)
    set_target_properties(tst_app_switch PROPERTIES AUTOMOC ON)
    target_compile_definitions(tst_app_switch PRIVATE
        IPUT_QML_BUILD="${PROJECT_BINARY_DIR}" IPUT_APP_SOURCE="${app_dir}")
    target_link_libraries(tst_app_switch PRIVATE iput-app-test-bridge Qt6::Test)
    add_dependencies(tst_app_switch iput-app)
    iput_add_isolated_test(NAME iput-app-switch COMMAND $<TARGET_FILE:tst_app_switch>)
    set_tests_properties(iput-app-switch PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    add_executable(tst_app_tooltip tst_app_tooltip.cpp)
    set_target_properties(tst_app_tooltip PROPERTIES AUTOMOC ON)
    target_compile_definitions(tst_app_tooltip PRIVATE
        IPUT_QML_BUILD="${PROJECT_BINARY_DIR}" IPUT_APP_SOURCE="${app_dir}")
    target_link_libraries(tst_app_tooltip PRIVATE iput-app-test-bridge Qt6::Test)
    add_dependencies(tst_app_tooltip iput-app)
    iput_add_isolated_test(NAME iput-app-tooltip COMMAND $<TARGET_FILE:tst_app_tooltip>)
    set_tests_properties(iput-app-tooltip PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

    foreach(unit IN ITEMS video_card_geometry volume_popup)
        add_executable(tst_${unit} tst_${unit}.cpp ../app/preview/video-surface.cpp)
        set_target_properties(tst_${unit} PROPERTIES AUTOMOC ON)
        target_include_directories(tst_${unit} PRIVATE "${app_dir}/preview")
        target_compile_definitions(tst_${unit} PRIVATE
            IPUT_QML_BUILD="${PROJECT_BINARY_DIR}" IPUT_APP_SOURCE="${app_dir}")
        target_link_libraries(tst_${unit} PRIVATE iput-app-test-bridge Qt6::Test)
        add_dependencies(tst_${unit} iput-app)
        string(REPLACE "_" "-" test_name "iput-${unit}")
        iput_add_isolated_test(NAME ${test_name} COMMAND $<TARGET_FILE:tst_${unit}>)
        set_tests_properties(${test_name} PROPERTIES TIMEOUT 30
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;SDL_AUDIODRIVER=dummy")
    endforeach()

    add_test(NAME qml-is-ui-only COMMAND "${CMAKE_COMMAND}"
        "-DQML_DIR=${PROJECT_SOURCE_DIR}/app/qml" -P "${CMAKE_CURRENT_SOURCE_DIR}/qml-is-ui-only.cmake")
    iput_add_isolated_test(NAME qml-icon-controls COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/qml-icon-controls.py" "${PROJECT_SOURCE_DIR}/app/qml")
    iput_add_isolated_test(NAME qml-icon-controls-checker COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/qml-icon-controls.py" --self-test)
    iput_add_isolated_test(NAME qml-svg-images COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/qml-svg-images.py" "${PROJECT_SOURCE_DIR}/app/qml")
    iput_add_isolated_test(NAME qml-svg-images-checker COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/qml-svg-images.py" --self-test)
    iput_add_isolated_test(NAME qml-action-button-sizing COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/qml-action-button-sizing.py" "${PROJECT_SOURCE_DIR}/app/qml")
    iput_add_isolated_test(NAME qml-action-button-sizing-checker COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/qml-action-button-sizing.py" --self-test)
    iput_add_isolated_test(NAME qml-ipod-art COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/qml-ipod-art.py" "${PROJECT_SOURCE_DIR}/app/qml")
    iput_add_isolated_test(NAME qml-ipod-art-checker COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/qml-ipod-art.py" --self-test)
    iput_add_isolated_test(NAME qml-width-caps COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/qml-width-caps.py" "${PROJECT_SOURCE_DIR}/app/qml")
    iput_add_isolated_test(NAME qml-width-caps-checker COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/qml-width-caps.py" --self-test)
    add_test(NAME qml-is-ui-only-checker COMMAND "${CMAKE_COMMAND}"
        "-DFIXTURE_DIR=${CMAKE_CURRENT_BINARY_DIR}/qml-checker-fixtures"
        "-DCHECKER=${CMAKE_CURRENT_SOURCE_DIR}/qml-is-ui-only.cmake"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/qml-is-ui-only-test.cmake")
    add_test(NAME qml-highlight-source COMMAND "${CMAKE_COMMAND}"
        "-DQML_DIR=${PROJECT_SOURCE_DIR}/app/qml" -P "${CMAKE_CURRENT_SOURCE_DIR}/qml-highlight-source.cmake")
    add_test(NAME qml-highlight-source-checker COMMAND "${CMAKE_COMMAND}"
        "-DFIXTURE_DIR=${CMAKE_CURRENT_BINARY_DIR}/qml-highlight-fixtures"
        "-DCHECKER=${CMAKE_CURRENT_SOURCE_DIR}/qml-highlight-source.cmake"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/qml-highlight-source-test.cmake")

    add_executable(tst_preview_autoplay_soak tst_preview_autoplay_soak.cpp)
    set_target_properties(tst_preview_autoplay_soak PROPERTIES AUTOMOC ON)
    target_include_directories(tst_preview_autoplay_soak PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(tst_preview_autoplay_soak PRIVATE iput-playback Qt6::Test)
    iput_add_isolated_test(NAME iput-preview-autoplay-soak COMMAND
        $<TARGET_FILE:tst_preview_autoplay_soak>)
    set_tests_properties(iput-preview-autoplay-soak PROPERTIES TIMEOUT 300
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SDL_AUDIODRIVER=dummy")

    foreach(unit IN ITEMS accent_bridge app_switch app_tooltip av_buffers av_owners no_truncation preview_570_autoplay
            choice_menus library_folders preview_autoplay_soak preview_player preview_source_order
            scaled_frame_bounds
            sync_eject_focus
            video_card_geometry video_surface_handoff volume_popup worker_supervisor)
        target_link_libraries(tst_${unit} PRIVATE iput-qml-warning-test)
    endforeach()
endif()

add_subdirectory(media)
add_subdirectory(library)
add_subdirectory(client)
add_subdirectory(daemon)

iput_add_isolated_test(NAME check-script COMMAND $<TARGET_FILE:Python3::Interpreter>
    "${CMAKE_CURRENT_SOURCE_DIR}/check-script-test.py")

set(IPUT_DBUS_API_CURRENT "${PROJECT_SOURCE_DIR}/dbus/dbus-api-current.md" CACHE FILEPATH
    "Current iPut API Markdown reference checked against the XML")
add_test(NAME iput-dbus-contract COMMAND "${CMAKE_COMMAND}"
    "-DHEADER=${IPUT_DBUS_HEADER}" "-DROOT_XML=${IPUT_DBUS_ROOT_XML}"
    "-DDEVICE_XML=${IPUT_DBUS_DEVICE_XML}" "-DJOB_XML=${IPUT_DBUS_JOB_XML}"
    "-DOBJECT_MANAGER_XML=${PROJECT_SOURCE_DIR}/dbus/object-manager.xml"
    "-DAPI_CURRENT=${IPUT_DBUS_API_CURRENT}"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/dbus-contract.cmake")

add_test(NAME iput-configure-without-qt-test COMMAND "${CMAKE_COMMAND}"
    -S "${PROJECT_SOURCE_DIR}" -B "${CMAKE_CURRENT_BINARY_DIR}/without-qt-test"
    -G "${CMAKE_GENERATOR}" "-DQt6_DIR=${Qt6_DIR}"
    "-DIPUT_BUILD_APP=${IPUT_BUILD_APP}" -DBUILD_TESTING=OFF -DCMAKE_DISABLE_FIND_PACKAGE_Qt6Test=TRUE)
set_tests_properties(iput-configure-without-qt-test PROPERTIES ENVIRONMENT "TMPDIR=${PROJECT_BINARY_DIR}")

add_test(NAME iput-sanitize-option-validation COMMAND "${CMAKE_COMMAND}"
    "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}" "-DBUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}/sanitize-option"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/check-sanitize-option.cmake")
set_tests_properties(iput-sanitize-option-validation PROPERTIES ENVIRONMENT "TMPDIR=${PROJECT_BINARY_DIR}")

# No test may write to the source tree. These two run before and after all the others.
set(source_tree "${CMAKE_CURRENT_SOURCE_DIR}/source-tree.py")
iput_add_isolated_test(NAME source-tree-self-test COMMAND $<TARGET_FILE:Python3::Interpreter>
    "${source_tree}" --self-test)
get_property(test_dirs DIRECTORY PROPERTY SUBDIRECTORIES)
foreach(dir IN LISTS test_dirs ITEMS "${CMAKE_CURRENT_SOURCE_DIR}")
    get_property(tests DIRECTORY "${dir}" PROPERTY TESTS)
    set_tests_properties(${tests} DIRECTORY "${dir}" PROPERTIES FIXTURES_REQUIRED source-tree)
endforeach()
set(source_tree_state "${CMAKE_CURRENT_BINARY_DIR}/source-tree.json")
add_test(NAME source-tree-before COMMAND $<TARGET_FILE:Python3::Interpreter> "${source_tree}"
    save "${PROJECT_SOURCE_DIR}" "${PROJECT_BINARY_DIR}" "${source_tree_state}")
add_test(NAME source-tree-unchanged COMMAND $<TARGET_FILE:Python3::Interpreter> "${source_tree}"
    compare "${PROJECT_SOURCE_DIR}" "${PROJECT_BINARY_DIR}" "${source_tree_state}")
set_tests_properties(source-tree-before PROPERTIES FIXTURES_SETUP source-tree)
set_tests_properties(source-tree-unchanged PROPERTIES FIXTURES_CLEANUP source-tree)
