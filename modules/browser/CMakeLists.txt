include("${CMAKE_CURRENT_SOURCE_DIR}/sources.cmake")
add_library(faifocode_browser_tools STATIC ${FAIFOCODE_BROWSER_TOOLS_SOURCES})
target_link_libraries(faifocode_browser_tools PUBLIC Qt6::Core faifocode_tool_locations)
target_link_libraries(faifocode_browser_tools PRIVATE FaifoCodeCM::core)
target_include_directories(faifocode_browser_tools PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
faifocode_enable_warnings(faifocode_browser_tools)
