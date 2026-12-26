# SPDX-License-Identifier: GPL-3.0-or-later
# Qt puts each test's absolute source and build directory on its compile command, so ccache
# would miss in every other directory. Give them only to tests that call QFINDTESTDATA.
# In any other test that call doesn't compile: run CMake again after adding the first one.

# Call before adding the tests.
macro(iput_hide_test_data_directories)
    set(QT_SKIP_DEFAULT_TESTCASE_DIRS ON)
    add_compile_definitions("$<$<BOOL:$<TARGET_PROPERTY:QT_SKIP_DEFAULT_TESTCASE_DIRS>>:\
QT_TESTCASE_BUILDDIR=nullptr;QT_TESTCASE_SOURCEDIR=run_cmake_again_for_QFINDTESTDATA>")
endmacro()

# Call after adding the tests, with their top directory.
function(iput_show_test_data_directories directory)
    get_property(targets DIRECTORY "${directory}" PROPERTY BUILDSYSTEM_TARGETS)
    foreach(target IN LISTS targets)
        get_target_property(sources ${target} SOURCES)
        get_target_property(source_dir ${target} SOURCE_DIR)
        foreach(source IN LISTS sources)
            get_filename_component(source "${source}" ABSOLUTE BASE_DIR "${source_dir}")
            if(source MATCHES "\\.cpp$" AND EXISTS "${source}")
                file(STRINGS "${source}" calls REGEX "QFINDTESTDATA" LIMIT_COUNT 1)
                if(calls)
                    # The source directory is enough to find the files.
                    set_target_properties(${target} PROPERTIES QT_SKIP_DEFAULT_TESTCASE_DIRS OFF
                        QT_TESTCASE_BUILDDIR "${PROJECT_SOURCE_DIR}")
                endif()
            endif()
        endforeach()
    endforeach()
    get_property(children DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
    foreach(child IN LISTS children)
        iput_show_test_data_directories("${child}")
    endforeach()
endfunction()
