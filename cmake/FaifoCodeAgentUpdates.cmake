# Dev builds keep the provider CLIs and the Claude sidecar current; staging and production builds
# never change them (docs/decisions/2026-12-15-dev-build-agent-updates.md).
#
# A build is staging or production when it is a production release, talks to the production or
# the staging relay, or carries a Sparkle update channel. Every other build (another relay, a
# loopback relay) is a dev build.

# Sets `out` to ON or OFF for `mode` (AUTO, ON or OFF), and stops the configure when ON is asked
# of a staging or production build.
function(faifocode_resolve_agent_updates out mode production control_url staging_url channel)
    string(TOUPPER "${mode}" mode)
    if(NOT mode MATCHES "^(AUTO|ON|OFF)$")
        message(FATAL_ERROR "FAIFOCODE_DEV_AGENT_UPDATES must be AUTO, ON or OFF; got '${mode}'")
    endif()
    set(release "")
    if(production)
        set(release "a production release")
    elseif(control_url STREQUAL "https://api.ketplus.app")
        set(release "a build for the production relay")
    elseif(NOT staging_url STREQUAL "" AND control_url STREQUAL staging_url)
        set(release "a build for the staging relay")
    elseif(NOT channel STREQUAL "")
        set(release "a build with the ${channel} update channel")
    endif()
    if(mode STREQUAL "ON" AND NOT release STREQUAL "")
        message(FATAL_ERROR
            "Agent updates are only for dev builds; FAIFOCODE_DEV_AGENT_UPDATES=ON is refused for ${release}")
    endif()
    if(mode STREQUAL "OFF" OR NOT release STREQUAL "")
        set(${out} OFF PARENT_SCOPE)
    else()
        set(${out} ON PARENT_SCOPE)
    endif()
endfunction()

function(faifocode_configure_agent_updates staging_url)
    set(FAIFOCODE_DEV_AGENT_UPDATES "AUTO" CACHE STRING
        "Let a dev build's daemon update the provider CLIs and the Claude sidecar: AUTO, ON or OFF")
    set_property(CACHE FAIFOCODE_DEV_AGENT_UPDATES PROPERTY STRINGS AUTO ON OFF)
    faifocode_resolve_agent_updates(enabled "${FAIFOCODE_DEV_AGENT_UPDATES}"
        "${FAIFOCODE_PRODUCTION_RELEASE}" "${FAIFOCODE_CONTROL_URL}" "${staging_url}"
        "${FAIFOCODE_UPDATE_CHANNEL}")
    set(FAIFOCODE_AGENT_UPDATES_ENABLED ${enabled} PARENT_SCOPE)
    message(STATUS "FaifoCode agent updates: ${enabled}")
endfunction()
