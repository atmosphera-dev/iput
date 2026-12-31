# Arch's libgpod-1.0.pc lists these as private, but the adapter calls GLib directly.
pkg_check_modules(GOBJECT REQUIRED IMPORTED_TARGET gobject-2.0)

add_library(iput-clock-command STATIC device/ipod_clock_command.cpp)
target_include_directories(iput-clock-command PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

add_library(iput-clock-helper STATIC device/ipod_clock_helper.cpp device/ipod_clock_linux.cpp)
target_include_directories(iput-clock-helper PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(iput-clock-helper PUBLIC iput-clock-command)

add_library(iput-core STATIC
    backup/backup.cpp
    device/battery.cpp
    device/device_identity.cpp
    device/device_look.cpp
    device/device_failure.cpp
    device/gpod_database.cpp
    device/ipod_clock.cpp
    device/new_ipod.cpp
    device/plug_action.cpp
    device/scsi_sysinfo.cpp
    files/rename.cpp
    files/trash.cpp
    history/play_history.cpp
    io/bounded-read.cpp
    io/one-pass-io.cpp
    library/library_index.cpp
    library/library_policy.cpp
    library/m3u8.cpp
    media/artwork.cpp
    media/cleanup.cpp
    media/compatibility.cpp
    media/conversion_cache.cpp
    media/converter.cpp
    media/device_admission.cpp
    media/encode_recipe.cpp
    media/frame_art.cpp
    media/framing.cpp
    media/import_rules.cpp
    media/media_failure.cpp
    media/music_video.cpp
    media/picture_area.cpp
    media/primary_stream.cpp
    media/probe.cpp
    media/probe_cache.cpp
    media/process_runner.cpp
    media/tag_preservation.cpp
    media/tag_writer.cpp
    planner/planner.cpp
    staging/media_kind.cpp
    staging/staging_folder.cpp
    staging/staging_path.cpp
)
target_include_directories(iput-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(iput-core
    PUBLIC Qt6::Core
    PRIVATE PkgConfig::GPOD PkgConfig::GOBJECT PkgConfig::TAGLIB PkgConfig::SQLITE3
)
