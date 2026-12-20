# SPDX-License-Identifier: GPL-3.0-or-later
add_library(iput-colors STATIC accent-colors.cpp accent-colors.h)
target_include_directories(iput-colors PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(iput-colors PUBLIC Qt6::Core)
