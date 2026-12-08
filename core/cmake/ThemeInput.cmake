# Source-only integration keeps upstream's examples, install rules and global
# compiler flags out of the application build. MIT notice ships with both editions.
include(FetchContent)
FetchContent_Declare(faifocode_miniz
    GIT_REPOSITORY https://github.com/richgel999/miniz.git
    GIT_TAG 77d0dce8627735138c51770d1799a1ef48f2117d # 3.1.2
    SOURCE_SUBDIR faifocode-source-only
)
FetchContent_MakeAvailable(faifocode_miniz)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/miniz-include")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/miniz-include/miniz_export.h" "#pragma once\n#define MINIZ_EXPORT\n")
add_library(faifocode_miniz STATIC
    "${faifocode_miniz_SOURCE_DIR}/miniz.c"
    "${faifocode_miniz_SOURCE_DIR}/miniz_tdef.c"
    "${faifocode_miniz_SOURCE_DIR}/miniz_tinfl.c"
    "${faifocode_miniz_SOURCE_DIR}/miniz_zip.c"
)
target_include_directories(faifocode_miniz SYSTEM PUBLIC
    "${faifocode_miniz_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/miniz-include")
set_target_properties(faifocode_miniz PROPERTIES POSITION_INDEPENDENT_CODE ON)
add_library(faifocode_theme_io STATIC
    src/ui/theme/io/ThemeInput.h
    src/ui/theme/io/Jsonc.cpp
    src/ui/theme/io/Xml.cpp
    src/ui/theme/io/ZipArchive.cpp
    src/ui/theme/io/IncludeResolver.cpp
)
target_link_libraries(faifocode_theme_io PUBLIC Qt6::Core PRIVATE faifocode_miniz)
target_include_directories(faifocode_theme_io PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>")
faifocode_enable_warnings(faifocode_theme_io)
add_library(FaifoCodeCM::theme_io ALIAS faifocode_theme_io)
