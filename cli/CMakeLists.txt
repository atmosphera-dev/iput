# SPDX-License-Identifier: GPL-3.0-or-later
include(GNUInstallDirs)

add_executable(iput main.cpp cli-arguments.cpp cli-arguments.h wait-until.h)
target_link_libraries(iput PRIVATE iput-client iput-dbus-contract)
install(TARGETS iput RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")

# Deliberately independent of Qt and the daemon/client libraries.
add_executable(iput-set-ipod-clock clock-helper-main.cpp)
target_link_libraries(iput-set-ipod-clock PRIVATE iput-clock-helper)
install(TARGETS iput-set-ipod-clock RUNTIME DESTINATION "${CMAKE_INSTALL_LIBEXECDIR}/iput")
