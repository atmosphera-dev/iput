add_library(iput-core STATIC
    device/device_look.cpp
    device/plug_action.cpp
    library/m3u8.cpp
    media/artwork.cpp
    media/compatibility.cpp
    media/encode_recipe.cpp
    media/framing.cpp
    media/music_video.cpp
    media/primary_stream.cpp
    planner/planner.cpp
    staging/media_kind.cpp
    staging/staging_path.cpp
)
target_include_directories(iput-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(iput-core
    PUBLIC Qt6::Core
)
