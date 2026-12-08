# ADR 0030: host side of faifocode_computer (settings, per-conversation launch and policy text).
add_library(faifocode_computer_tools STATIC
    src/ComputerAgentInstructions.cpp
    src/ComputerAgentInstructions.h
    src/ComputerToolLaunch.cpp
    src/ComputerToolLaunch.h
)
target_link_libraries(faifocode_computer_tools PUBLIC Qt6::Core PRIVATE FaifoCodeCM::core)
target_include_directories(faifocode_computer_tools PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>"
)
faifocode_enable_warnings(faifocode_computer_tools)
