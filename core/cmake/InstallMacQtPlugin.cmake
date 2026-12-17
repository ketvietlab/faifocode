function(faifocode_install_qt_plugin bundle target plugin_type)
    if(NOT TARGET "${target}")
        message(FATAL_ERROR "Required Qt plugin target is unavailable: ${target}")
    endif()
    get_target_property(plugin_source "${target}" IMPORTED_LOCATION_RELEASE)
    if(NOT plugin_source)
        get_target_property(plugin_source "${target}" IMPORTED_LOCATION)
    endif()
    if(NOT plugin_source)
        message(FATAL_ERROR "Cannot locate required Qt plugin: ${target}")
    endif()
    file(REAL_PATH "${plugin_source}" plugin_real_path)
    get_filename_component(plugin_name "${plugin_real_path}" NAME)
    install(PROGRAMS "${plugin_real_path}"
        DESTINATION "${bundle}/Contents/PlugIns/${plugin_type}"
        COMPONENT Runtime
    )
    set(faifocode_installed_qt_plugins
        ${faifocode_installed_qt_plugins}
        "${bundle}/Contents/PlugIns/${plugin_type}/${plugin_name}"
        PARENT_SCOPE
    )
endfunction()
