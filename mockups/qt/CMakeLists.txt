# FaifoCode Qt mock: the interactive design reference for FaifoCode Pro, built with the Faifo Qt kit
# (ketvietlab/faifo-qt). It replaces faifocode.ketatlas (ADR 0033). It is a standalone project and
# is not part of the Lite or Pro build.
cmake_minimum_required(VERSION 3.24)
project(faifocode_qt_mock VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Qml Quick QuickControls2 Svg Test Widgets LinguistTools)
qt_standard_project_setup(REQUIRES 6.8)

include(FetchContent)

# Match the app pin: develop includes #55 (multi-line fields/mentions), #56
# (toast bottom avoidance used by this mock) and #60 (the notched FaifoStepSlider of
# the Model & context dialog). FETCHCONTENT_SOURCE_DIR_FAIFOQT
# points at a local checkout instead. FaifoQt::Widgets provides faifo::printImage():
# the image viewer uses the system widget print dialog, as in the app.
set(FAIFOQT_BUILD_WIDGETS ON CACHE BOOL "" FORCE)
FetchContent_Declare(faifoqt
    GIT_REPOSITORY https://github.com/ketvietlab/faifo-qt.git
    GIT_TAG 06db6bc424d147c1efc41a450004cc6e454737d2 # Same revision as core/cmake/Dependencies.cmake
)
FetchContent_MakeAvailable(faifoqt)

# Porto Faifo Sans and Mono 1.3.0 (SIL OFL 1.1), the official release archives, pinned by the
# same SHA-256 as core/cmake/BundledFonts.cmake.
set(FAIFOCODE_MOCK_PORTO_FAIFO_SANS_ARCHIVE "" CACHE FILEPATH "Local copy of PFSans-1.3.0.zip")
set(FAIFOCODE_MOCK_PORTO_FAIFO_MONO_ARCHIVE "" CACHE FILEPATH "Local copy of PFMono-1.3.0.zip")
set(porto_faifo_release "https://github.com/ketvietlab/porto-faifo/releases/download/v1.3.0")
set(porto_faifo_sans_url "${porto_faifo_release}/PFSans-1.3.0.zip")
set(porto_faifo_mono_url "${porto_faifo_release}/PFMono-1.3.0.zip")
if(FAIFOCODE_MOCK_PORTO_FAIFO_SANS_ARCHIVE)
    set(porto_faifo_sans_url "${FAIFOCODE_MOCK_PORTO_FAIFO_SANS_ARCHIVE}")
endif()
if(FAIFOCODE_MOCK_PORTO_FAIFO_MONO_ARCHIVE)
    set(porto_faifo_mono_url "${FAIFOCODE_MOCK_PORTO_FAIFO_MONO_ARCHIVE}")
endif()
FetchContent_Declare(faifocode_mock_porto_faifo_sans
    URL "${porto_faifo_sans_url}"
    URL_HASH SHA256=3e800ff7d79dff94083e08e8beebdce1359721c305d02124bcb6c1ce06faeceb
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR no-cmake-project
)
FetchContent_Declare(faifocode_mock_porto_faifo_mono
    URL "${porto_faifo_mono_url}"
    URL_HASH SHA256=90647503b45f19f3756b88ac5592ace9d87155c6f49abc871aaf02facfc61a1f
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR no-cmake-project
)
FetchContent_MakeAvailable(faifocode_mock_porto_faifo_sans faifocode_mock_porto_faifo_mono)

qt_add_executable(faifocode_qt_mock MACOSX_BUNDLE src/main.cpp src/MockController.h
                  src/MockController.cpp src/MacTitleBar.h
                  src/WorkflowChecks.h src/WorkflowChecks.cpp)
# The window buttons in the sidebar's top band (MacTitleBar.h); a no-op elsewhere.
if(APPLE)
    enable_language(OBJCXX)
    target_sources(faifocode_qt_mock PRIVATE src/MacTitleBar.mm)
    target_link_libraries(faifocode_qt_mock PRIVATE "-framework AppKit")
else()
    target_sources(faifocode_qt_mock PRIVATE src/MacTitleBarStub.cpp)
endif()
set_target_properties(faifocode_qt_mock PROPERTIES OUTPUT_NAME "FaifoCodeMock")

# Share T-56's product wording; keep only additional mock copy in the local catalog.
qt_add_lrelease(TS_FILES ../../modules/remote/translations/faifocode_teams_vi.ts
                        translations/mock_teams_vi.ts
                QM_FILES_OUTPUT_VARIABLE mock_team_qm_files)
qt_add_resources(faifocode_qt_mock mock_team_translations
    PREFIX "/mock/i18n" BASE "${CMAKE_CURRENT_BINARY_DIR}" FILES ${mock_team_qm_files})

file(GLOB_RECURSE mock_qml RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" CONFIGURE_DEPENDS qml/*.qml qml/*.js)
set_source_files_properties(qml/Fixtures.qml qml/TranscriptFixtures.qml PROPERTIES
                            QT_QML_SINGLETON_TYPE TRUE)
# The logo's drawing, shared with the desktop app.
foreach(theme light dark)
    set_source_files_properties(../../core/assets/brand/faifocode-logo-${theme}.svg PROPERTIES
                                QT_RESOURCE_ALIAS assets/faifocode-logo-${theme}.svg)
endforeach()
foreach(icon faifocode-app-icon.png faifocode-icon.svg faifocode-icon-dark.svg)
    set_source_files_properties(../../assets/brand/${icon} PROPERTIES QT_RESOURCE_ALIAS assets/${icon})
endforeach()
qt_add_qml_module(faifocode_qt_mock
    URI FaifoCodeMock
    VERSION 1.0
    QML_FILES ${mock_qml}
    RESOURCES ../../core/assets/brand/faifocode-logo-light.svg ../../core/assets/brand/faifocode-logo-dark.svg
              ../../assets/brand/faifocode-app-icon.png ../../assets/brand/faifocode-icon.svg
              ../../assets/brand/faifocode-icon-dark.svg
              assets/screenshot-sidebar.png assets/screenshot-editor.png
              assets/screenshot-settings.png
              assets/mermaid/shared-clock-light@2x.png assets/mermaid/shared-clock-dark@2x.png
              assets/mermaid/agent-turn-light@2x.png assets/mermaid/agent-turn-dark@2x.png
              assets/connections/desktop-question-light.png assets/connections/desktop-question-dark.png
              assets/connections/mobile-question-light.png assets/connections/mobile-question-dark.png
)

set(porto_faifo_sans_ttf "${faifocode_mock_porto_faifo_sans_SOURCE_DIR}/TTF")
set(porto_faifo_mono_ttf "${faifocode_mock_porto_faifo_mono_SOURCE_DIR}/TTF")
qt_add_resources(faifocode_qt_mock mock_fonts
    PREFIX "/fonts"
    BASE "${porto_faifo_sans_ttf}"
    FILES
        "${porto_faifo_sans_ttf}/PortoFaifoSans-Light.ttf"
        "${porto_faifo_sans_ttf}/PortoFaifoSans-Regular.ttf"
        "${porto_faifo_sans_ttf}/PortoFaifoSans-Medium.ttf"
        "${porto_faifo_sans_ttf}/PortoFaifoSans-SemiBold.ttf"
        "${porto_faifo_sans_ttf}/PortoFaifoSans-Bold.ttf"
)
qt_add_resources(faifocode_qt_mock mock_mono
    PREFIX "/fonts"
    BASE "${porto_faifo_mono_ttf}"
    FILES
        "${porto_faifo_mono_ttf}/PortoFaifoMono-Regular.ttf"
        "${porto_faifo_mono_ttf}/PortoFaifoMono-Medium.ttf"
)

# The Mermaid samples' sources, shown by the fixtures and rendered by tools/render_mermaid.py.
qt_add_resources(faifocode_qt_mock mock_mermaid
    PREFIX "/mermaid"
    BASE mermaid
    FILES mermaid/shared-clock.mmd mermaid/agent-turn.mmd
)

# The repository's licensing document, the long Markdown sample the editor previews.
qt_add_resources(faifocode_qt_mock mock_docs
    PREFIX "/docs"
    BASE ../../docs
    FILES ../../docs/licensing.md
)

target_link_libraries(faifocode_qt_mock PRIVATE FaifoQt::Quick FaifoQt::QuickPlugin FaifoQt::Widgets Qt6::Gui
                                              Qt6::Qml Qt6::Test Qt6::Widgets
                                              Qt6::Quick Qt6::QuickControls2 Qt6::Svg)

# Run the mock's existing deterministic QML model suites through CTest.
include(CTest)
if(BUILD_TESTING)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME mock_team_copy_catalog
             COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_team_copy.py")
    add_test(NAME mock_team_language
             COMMAND $<TARGET_FILE:faifocode_qt_mock> --screen=teams --state=vi --check-state)
    set_tests_properties(mock_team_copy_catalog mock_team_language PROPERTIES
                         ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)
    find_program(FAIFOCODE_MOCK_QMLTESTRUNNER qmltestrunner
                 HINTS "${Qt6_DIR}/../../../bin" REQUIRED)
    add_test(NAME mock_atlas_offline_flow
             COMMAND $<TARGET_FILE:faifocode_qt_mock> --screen=atlas --size=1440x900 --check-state)
    set_tests_properties(mock_atlas_offline_flow PROPERTIES
                         ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)
    foreach(suite ContentTabsModel PlanRunModel ScheduleRules TeamContext TeamPlanning DiffReview RequestDiff Attention PrStatus
                  WorktreeSetup Builds WorktreeResources Rewind BrowserWatch WorkflowStore)
        add_test(NAME mock_${suite}
                 COMMAND "${FAIFOCODE_MOCK_QMLTESTRUNNER}" -input
                         "${CMAKE_CURRENT_SOURCE_DIR}/tests/tst_${suite}.qml")
        set_tests_properties(mock_${suite} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)
    endforeach()
    foreach(state empty policies)
        add_test(NAME mock_schedule_${state}_startup COMMAND $<TARGET_FILE:faifocode_qt_mock> --screen=schedules --state=${state} --check-state)
        set_tests_properties(mock_schedule_${state}_startup PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)
    endforeach()
    foreach(state schedule-new schedule-repeat schedule-ready schedule-existing schedule-more schedule-at schedule-weekly)
        add_test(NAME mock_${state}_startup COMMAND $<TARGET_FILE:faifocode_qt_mock> --screen=workspace --state=${state} --size=1024x640 --check-state)
        set_tests_properties(mock_${state}_startup PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)
    endforeach()
    add_test(NAME mock_scheduled_team_startup COMMAND $<TARGET_FILE:faifocode_qt_mock> --screen=teams --state=scheduled --check-state)
    set_tests_properties(mock_scheduled_team_startup PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)
    foreach(panel new-team-repeat-invalid new-team-start-invalid new-team-members)
        add_test(NAME mock_${panel}_startup COMMAND $<TARGET_FILE:faifocode_qt_mock> --screen=teams --open=${panel} --check-state)
        set_tests_properties(mock_${panel}_startup PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)
    endforeach()
    foreach(state create create-off empty draft owner review changes approved stale merging merge-error merged active reopened impact missing-reference live)
        add_test(NAME mock_planning_${state} COMMAND $<TARGET_FILE:faifocode_qt_mock>
                 --screen=teams --state=planning-${state} --size=1024x640 --check-state)
        set_tests_properties(mock_planning_${state} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)
    endforeach()
    add_test(NAME mock_smoke COMMAND $<TARGET_FILE:faifocode_qt_mock> --smoke)
    set_tests_properties(mock_smoke PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)
    add_test(NAME mock_decision_keyboard COMMAND $<TARGET_FILE:faifocode_qt_mock>
             --screen=workspace --state=decision --size=1024x640 --zoom=1.25 --check-state)
    set_tests_properties(mock_decision_keyboard PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)
    foreach(theme light dark)
        add_test(NAME mock_pull_requests_${theme} COMMAND $<TARGET_FILE:faifocode_qt_mock>
                 --screen=workspace --state=pull-requests-test --size=1440x900 --${theme} --check-state)
        set_tests_properties(mock_pull_requests_${theme} PROPERTIES
                             ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)
    endforeach()
    add_test(NAME mock_pull_requests_narrow_workspace COMMAND $<TARGET_FILE:faifocode_qt_mock>
             --screen=workspace --state=pull-requests-all --size=1024x640 --zoom=1.25 --dark --check-state)
    add_test(NAME mock_pull_requests_narrow_team COMMAND $<TARGET_FILE:faifocode_qt_mock>
             --screen=teams --state=pull-requests --size=1024x640 --zoom=1.25 --light --check-state)
    set_tests_properties(mock_pull_requests_narrow_workspace mock_pull_requests_narrow_team PROPERTIES
                         ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)
    # The review, attention, pull request, worktree and rewind flows: the start states play the
    # flow with pointer and keyboard (src/WorkflowChecks.cpp), the others must render cleanly.
    function(add_flow_test name)
        add_test(NAME mock_flow_${name} COMMAND $<TARGET_FILE:faifocode_qt_mock> ${ARGN} --check-state)
        set_tests_properties(mock_flow_${name} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)
    endfunction()
    add_flow_test(review_light --screen=workspace --state=review --light)
    add_flow_test(review_narrow --screen=workspace --state=review --size=1024x640 --zoom=1.25 --dark)
    add_flow_test(request_diff_light --screen=workspace --state=request --light)
    add_flow_test(request_diff_narrow --screen=workspace --state=request --size=1024x640 --zoom=1.25 --dark)
    add_flow_test(attention_light --screen=attention --light)
    add_flow_test(attention_narrow --screen=attention --size=1024x640 --zoom=1.25 --dark)
    add_flow_test(attention_offline --screen=attention --state=offline --dark)
    set(narrow --size=1024x640 --zoom=1.25 --dark)
    add_flow_test(pull_requests_light --screen=attention --state=pull-requests --light)
    add_flow_test(pull_requests_narrow --screen=attention --state=pull-requests ${narrow})
    add_flow_test(worktree_setup_light --screen=workspace --state=worktree --light)
    add_flow_test(worktree_setup_narrow --screen=workspace --state=worktree ${narrow})
    add_flow_test(build_light --screen=workspace --state=build --light)
    add_flow_test(build_narrow --screen=workspace --state=build ${narrow})
    add_flow_test(worktrees_light --screen=worktrees --light)
    add_flow_test(worktrees_narrow --screen=worktrees ${narrow})
    add_flow_test(rewind_light --screen=workspace --state=rewind --light)
    add_flow_test(rewind_narrow --screen=workspace --state=rewind ${narrow})
    add_flow_test(browser_light --screen=workspace --state=browser --light)
    add_flow_test(browser_narrow --screen=workspace --state=browser ${narrow})
    # Context limits: the settings dialog and New team by keyboard, a failed save and its retry,
    # and every state without clipped or overflowing text.
    foreach(panel team-context new-team-context team-review)
        add_flow_test(${panel}_light --screen=teams --open=${panel} --light)
        add_flow_test(${panel}_narrow --screen=teams --open=${panel} ${narrow})
        add_flow_test(${panel}_vi --screen=teams --state=vi --open=${panel} ${narrow})
    endforeach()
    # A wrong start or repeat says so under its own field.
    add_flow_test(new-team-repeat_light --screen=teams --open=new-team-repeat --light)
    add_flow_test(new-team-repeat_narrow --screen=teams --open=new-team-repeat ${narrow})
    add_flow_test(new-team-repeat_zoom --screen=teams --open=new-team-repeat --size=1024x640 --zoom=1.5 --light)
    add_flow_test(team-review_zoom --screen=teams --open=team-review --size=1024x640 --zoom=1.5 --light)
    add_flow_test(new-team-context_zoom --screen=teams --open=new-team-context --size=1024x900 --zoom=1.5 --light)
endif()
