# SPDX-License-Identifier: GPL-3.0-or-later
qt_add_dbus_adaptor(adaptors "${IPUT_DBUS_ROOT_XML}"
    "${CMAKE_CURRENT_SOURCE_DIR}/fixture.h" FakeService fake_root_adaptor FakeRootAdaptor)
qt_add_dbus_adaptor(adaptors "${IPUT_DBUS_DEVICE_XML}"
    "${CMAKE_CURRENT_SOURCE_DIR}/fixture.h" FakeDevice fake_device_adaptor FakeDeviceAdaptor)
add_library(iput-fake-fixture STATIC fixture.cpp fixture.h ${adaptors})
set_target_properties(iput-fake-fixture PROPERTIES AUTOMOC ON)
target_include_directories(iput-fake-fixture PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
    PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(iput-fake-fixture PRIVATE IPUT_MOCK_ART="${PROJECT_SOURCE_DIR}/app/assets")
target_link_libraries(iput-fake-fixture PUBLIC iput-daemon)

add_executable(fake-iputd main.cpp)
target_link_libraries(fake-iputd PRIVATE iput-fake-fixture)
