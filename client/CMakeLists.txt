# SPDX-License-Identifier: GPL-3.0-or-later
foreach(kind IN ITEMS ROOT DEVICE JOB)
    string(TOLOWER "${kind}" proxy)
    set_source_files_properties("${IPUT_DBUS_${kind}_XML}" PROPERTIES
        CLASSNAME "IPut${kind}Proxy" NO_NAMESPACE TRUE)
    qt_add_dbus_interface(proxies "${IPUT_DBUS_${kind}_XML}" "${proxy}_proxy")
endforeach()

add_library(iput-client STATIC ${proxies}
    browser.cpp browser.h row-actions.cpp row-actions.h drafts.cpp drafts.h
    item-handles.cpp item-handles.h
    content-types.cpp content-types.h
    choices.cpp choices.h setup.cpp setup.h settings-drafts.cpp settings-drafts.h
    client-types.cpp client-types.h job-tracker.cpp job-tracker.h service-connection.cpp service-connection.h
    notice-center.cpp notice-center.h settings-writer.cpp settings-writer.h)
set_target_properties(iput-client PROPERTIES AUTOMOC ON POSITION_INDEPENDENT_CODE ON)
target_include_directories(iput-client PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
    PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(iput-client PUBLIC Qt6::Core Qt6::DBus PRIVATE iput-dbus-contract)
