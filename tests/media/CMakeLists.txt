# SPDX-License-Identifier: GPL-3.0-or-later
add_iput_core_test(probe)
add_iput_core_test(process_runner)
add_iput_core_test(converter)
add_iput_core_test(conversion_cache)
add_iput_core_test(one_pass_io)
add_iput_core_test(tag_writer)
add_iput_core_test(device_admission)
add_iput_core_test(frame_art)
add_iput_core_test(artwork_resolver)
add_iput_core_test(cleanup)
add_iput_core_test(native_music)
add_iput_core_test(import_rules)
add_iput_core_executable(picture_area)
iput_add_split_test(NAME iput-picture_area COMMAND $<TARGET_FILE:tst_picture_area>
    PART letterbox cropsASourceLetterboxForFillAndWhole
    PART whole-picture keepsThePadIputAddsForWholeOnly)
