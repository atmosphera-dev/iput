# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.28)
project(iPut VERSION 0.1.3 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(CTest)
set(qt_components Core DBus Qml Quick)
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
add_subdirectory(daemon)
add_subdirectory(client)
add_subdirectory(cli)
add_subdirectory(app)
add_subdirectory(tools)
add_subdirectory(data)

include(GNUInstallDirs)
install(FILES LICENSE LICENSES/MIT-tabler-icons.txt DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/iput")

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
