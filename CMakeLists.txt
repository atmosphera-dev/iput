# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.28)
project(iPut VERSION 0.1.17 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# No source file is a C++ module, so don't scan each one for imports.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

include(CTest)
set(IPUT_SANITIZE "" CACHE STRING "Sanitizer lane: address (with UBSan) or thread")
set_property(CACHE IPUT_SANITIZE PROPERTY STRINGS "" address thread)
if(NOT IPUT_SANITIZE STREQUAL "")
    if(NOT IPUT_SANITIZE MATCHES "^(address|thread)$")
        message(FATAL_ERROR "IPUT_SANITIZE must be address or thread")
    endif()
    if(IPUT_SANITIZE STREQUAL "address")
        set(IPUT_SANITIZE_FLAGS -fsanitize=address,undefined -fno-omit-frame-pointer)
    else()
        set(IPUT_SANITIZE_FLAGS -fsanitize=thread -fno-omit-frame-pointer)
    endif()
    add_compile_options(${IPUT_SANITIZE_FLAGS})
    add_link_options(${IPUT_SANITIZE_FLAGS})
endif()
option(IPUT_BUILD_APP "Build the desktop app" ON)
set(qt_components Core DBus)
if(IPUT_BUILD_APP)
    list(APPEND qt_components Qml Quick)
endif()
if(BUILD_TESTING)
    list(APPEND qt_components Test)
endif()
find_package(Qt6 6.8 REQUIRED COMPONENTS ${qt_components})
find_package(PkgConfig REQUIRED)
pkg_check_modules(GPOD REQUIRED IMPORTED_TARGET libgpod-1.0)
pkg_check_modules(TAGLIB REQUIRED IMPORTED_TARGET taglib>=2.0)
pkg_check_modules(SQLITE3 REQUIRED IMPORTED_TARGET sqlite3)

add_subdirectory(core)
add_subdirectory(dbus)
add_subdirectory(colors)
add_subdirectory(daemon)
add_subdirectory(client)
add_subdirectory(cli)
if(IPUT_BUILD_APP)
    add_subdirectory(playback)
    add_subdirectory(app)
endif()
if(IPUT_BUILD_APP OR BUILD_TESTING)
    add_subdirectory(tools)
endif()
add_subdirectory(data)

include(GNUInstallDirs)
install(FILES LICENSE LICENSES/MIT-tabler-icons.txt DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/iput")

if(BUILD_TESTING)
    # Qt puts each test's absolute source and build directory on its compile command, so ccache
    # would miss in every other directory. Only the tests below get them: they call QFINDTESTDATA,
    # which doesn't compile in any other test.
    set(QT_SKIP_DEFAULT_TESTCASE_DIRS ON)
    add_compile_definitions("$<$<BOOL:$<TARGET_PROPERTY:QT_SKIP_DEFAULT_TESTCASE_DIRS>>:\
QT_TESTCASE_BUILDDIR=nullptr;QT_TESTCASE_SOURCEDIR=add_this_test_to_the_QFINDTESTDATA_list>")
    add_subdirectory(tests)
    set_target_properties(tst_daemon_logic tst_daemon_memory_report tst_daemon_sync tst_fake_iputd
        tst_gpod_roundtrip tst_native_music tst_new_ipod tst_probe PROPERTIES
        QT_SKIP_DEFAULT_TESTCASE_DIRS OFF QT_TESTCASE_BUILDDIR "${PROJECT_SOURCE_DIR}")
endif()
