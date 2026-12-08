option(FAIFOCODE_USE_COMPILER_CACHE "Use sccache or ccache when available" ON)

if(FAIFOCODE_USE_COMPILER_CACHE)
    find_program(FAIFOCODE_COMPILER_CACHE_PROGRAM NAMES sccache ccache)
    if(FAIFOCODE_COMPILER_CACHE_PROGRAM)
        set(CMAKE_C_COMPILER_LAUNCHER
            "${FAIFOCODE_COMPILER_CACHE_PROGRAM}"
            CACHE STRING "C compiler cache launcher" FORCE
        )
        set(CMAKE_CXX_COMPILER_LAUNCHER
            "${FAIFOCODE_COMPILER_CACHE_PROGRAM}"
            CACHE STRING "C++ compiler cache launcher" FORCE
        )
        message(STATUS "Compiler cache: ${FAIFOCODE_COMPILER_CACHE_PROGRAM}")
    else()
        message(STATUS "Compiler cache: unavailable (install sccache or ccache)")
    endif()
endif()
