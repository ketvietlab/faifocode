# ADR 0141: build options were KETPLUS_<name> before the FaifoCode rename. A build tree
# configured before it, or a script that still passes -DKETPLUS_<name>, keeps its value:
# each old cache entry moves to FAIFOCODE_<name> once, with a deprecation warning.
# Include this before the first option() or cached set().
# KETPLUS_CONTROL_URL and KETPLUS_NODE_CACHE are also environment variables and keep their
# names until the runtime names move; KETPLUS_SYNTAX_* belong to the ketplus-syntax library.
get_cmake_property(faifocode_legacy_cache_variables CACHE_VARIABLES)
foreach(faifocode_legacy_name IN LISTS faifocode_legacy_cache_variables)
    if(NOT faifocode_legacy_name MATCHES "^KETPLUS_(.+)$")
        continue()
    endif()
    # Read the match before the next MATCHES resets CMAKE_MATCH_1.
    set(faifocode_new_name "FAIFOCODE_${CMAKE_MATCH_1}")
    if(faifocode_legacy_name MATCHES "^KETPLUS_(SYNTAX_.*|CONTROL_URL|NODE_CACHE)$")
        continue()
    endif()
    get_property(faifocode_legacy_type CACHE "${faifocode_legacy_name}" PROPERTY TYPE)
    if(faifocode_legacy_type STREQUAL "INTERNAL")
        continue()
    endif()
    if(NOT DEFINED CACHE{${faifocode_new_name}})
        if(faifocode_legacy_type STREQUAL "UNINITIALIZED")
            set(faifocode_legacy_type STRING)
        endif()
        set("${faifocode_new_name}" "$CACHE{${faifocode_legacy_name}}" CACHE
            "${faifocode_legacy_type}" "Set from ${faifocode_legacy_name}")
        message(DEPRECATION
            "${faifocode_legacy_name} is now ${faifocode_new_name}; the old name is read once.")
    endif()
    unset("${faifocode_legacy_name}" CACHE)
endforeach()
