# Tests never put windows on the developer's screen: every test added in the calling directory
# draws offscreen, whatever its own ENVIRONMENT says and whatever the shell exported. The
# override runs when the directory finishes, so it also covers tests added after the call.
# On Windows the offscreen platform also needs the system fonts (see below).
function(faifocode_tests_offscreen)
    cmake_language(DEFER CALL _faifocode_tests_offscreen_now)
endfunction()

function(_faifocode_tests_offscreen_now)
    get_property(tests DIRECTORY PROPERTY TESTS)
    if(tests)
        set_property(TEST ${tests} APPEND PROPERTY
            ENVIRONMENT_MODIFICATION "QT_QPA_PLATFORM=set:offscreen")
    endif()
    # Qt's offscreen platform has no fonts on Windows: without a font directory every glyph
    # is a box, so text and the layouts around it measure nothing like the app.
    if(tests AND WIN32)
        file(TO_CMAKE_PATH "$ENV{WINDIR}/Fonts" fonts)
        set_property(TEST ${tests} APPEND PROPERTY
            ENVIRONMENT_MODIFICATION "QT_QPA_FONTDIR=set:${fonts}")
    endif()
endfunction()
