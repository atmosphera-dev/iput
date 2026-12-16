# SPDX-License-Identifier: GPL-3.0-or-later
include(GNUInstallDirs)

set(IPUT_UDEV_RULESDIR "${CMAKE_INSTALL_LIBDIR}/udev/rules.d" CACHE PATH "udev rules directory")
set(IPUT_SYSTEMD_USERDIR "${CMAKE_INSTALL_LIBDIR}/systemd/user" CACHE PATH "systemd user unit directory")

configure_file(iputd.service.in iputd.service @ONLY)
install(FILES 70-iput.rules DESTINATION "${IPUT_UDEV_RULESDIR}")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/iputd.service" DESTINATION "${IPUT_SYSTEMD_USERDIR}")
# dbus/CMakeLists.txt already configures and installs the matching session bus service.
