add_library(faifocode_atlas STATIC
    src/atlas/AtlasProcess.cpp
    src/atlas/ManagedAtlasViewers.cpp
    src/atlas/ManagedAtlasViewers.h
    src/atlas/AtlasRendererPermission.cpp
    src/atlas/AtlasRendererPermission.h
    src/atlas/AtlasProcess.h
    src/atlas/AtlasThumbnailCache.cpp
    src/atlas/AtlasThumbnailCache.h
    src/atlas/AtlasTab.cpp
    src/atlas/AtlasTab.h
    src/workspace/AtlasIndex.cpp
    src/workspace/AtlasIndex.h
)
target_link_libraries(faifocode_atlas PUBLIC
    Qt6::Concurrent
    Qt6::Network
    Qt6::Svg
    Qt6::WebView
    Qt6::Widgets
    faifocode_tool_locations
    faifocode_typography
    FaifoQt::Widgets
    FaifoCodeCM::core
)
target_include_directories(faifocode_atlas PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
faifocode_enable_warnings(faifocode_atlas)
