cmake_minimum_required(VERSION 3.24)
# Match the UTF-8 console used by Visual Studio/Ninja when parsing localized MSVC dependencies.
if(CMAKE_HOST_WIN32)
    execute_process(COMMAND cmd.exe /d /c "chcp 65001 >nul")
endif()
project(ParamForge VERSION 4.0.0 LANGUAGES C CXX)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)
set_property(GLOBAL PROPERTY PREDEFINED_TARGETS_FOLDER "CMake")
if(DEFINED PARAMFORGE_MSVC_INCLUDES_PREFIX)
    set(CMAKE_CL_SHOWINCLUDES_PREFIX "${PARAMFORGE_MSVC_INCLUDES_PREFIX}")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
option(PARAMFORGE_BUILD_DESKTOP "Build the desktop application" ON)
include(CTest)
add_subdirectory(src/compute)
set(PARAMFORGE_QT_ROOT "$ENV{PARAMFORGE_QT_ROOT}" CACHE PATH "Qt SDK directory")
if(WIN32 AND NOT PARAMFORGE_QT_ROOT)
    set(PARAMFORGE_QT_ROOT "C:/Qt/6.12.0/msvc2022_64" CACHE PATH "Qt SDK directory" FORCE)
endif()
if(PARAMFORGE_QT_ROOT)
    list(PREPEND CMAKE_PREFIX_PATH "${PARAMFORGE_QT_ROOT}")
endif()
find_package(Qt6 6.12 REQUIRED COMPONENTS Core)
if(BUILD_TESTING)
    find_package(Qt6 6.12 REQUIRED COMPONENTS Test)
endif()
if(PARAMFORGE_BUILD_DESKTOP)
    find_package(Qt6 6.12 REQUIRED COMPONENTS Widgets OpenGLWidgets Concurrent)
endif()
include(FetchContent)
set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
FetchContent_Declare(json URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(miniz URL https://github.com/richgel999/miniz/archive/refs/tags/3.1.2.tar.gz URL_HASH SHA256=98468f8924934b723276680f85238b6c78bf1f8b49b4459cc9b7214a20e2e9fb DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(json miniz)
include(src/files/step.cmake)
# Legacy build target name: only the Qt and compatibility facade, not the numerical kernel.
add_library(ParamForge.Core STATIC
    src/core/documentation.h src/core/documentation.cpp
    src/core/card_additions.h src/core/card_additions.cpp
    src/core/model.h src/core/geometry.h src/core/turning_profile.h src/core/turning_profile.cpp
    src/core/profile_planning.cpp src/core/profile_validation.cpp
    src/core/native_plan_adapter.h src/core/native_plan_adapter.cpp
    src/core/profile_plan_adapter.h src/core/profile_plan_adapter.cpp
    src/core/sleeve_input_adapter.h src/core/legacy_numeric_adapter.h
    src/core/legacy_prepare_adapter.h src/core/legacy_prepare_adapter.cpp
    src/core/raw_profile_job.h src/core/profile_prepare_adapter.h src/core/profile_prepare_adapter.cpp
    src/core/profile_process_adapter.h src/core/profile_process_adapter.cpp
    src/core/engine.h src/core/tolerances.h src/core/tooling.h src/core/planning.h src/core/postprocessor.h src/core/verifier.h src/core/operations.h
    src/core/model.cpp src/core/tolerances.cpp src/core/engine.cpp src/core/tooling.cpp
    src/core/planning.cpp src/core/postprocessor.cpp src/core/verifier.cpp src/core/operations.cpp
    src/resources/resources.qrc)
target_include_directories(ParamForge.Core PUBLIC src)
target_link_libraries(ParamForge.Core PUBLIC Qt6::Core PRIVATE ParamForge.Compute)
target_compile_definitions(ParamForge.Core PUBLIC QT_NO_KEYWORDS PARAMFORGE_VERSION="${PROJECT_VERSION}")
add_library(ParamForge.Files STATIC src/files/projects.h src/files/projects.cpp src/files/cards.cpp
    src/files/kit_location.h src/files/kit_location.cpp
    src/files/step_import.cpp src/files/step_import.h src/files/part_file.cpp src/files/part_file.h
    src/files/step_preview_protocol.cpp src/files/step_preview_protocol.h
    src/files/step_full_profile_protocol.cpp src/files/step_full_profile_protocol.h
    src/files/analytic_step_copy_io.cpp src/files/analytic_step_copy_io.h
    src/files/analytic_draft_file.cpp src/files/analytic_draft_file.h
    src/files/analytic_draft_session.cpp src/files/analytic_draft_session.h)
add_dependencies(ParamForge.Files ParamForge.Step)
target_link_libraries(ParamForge.Files PUBLIC ParamForge.Core PRIVATE ParamForge.Compute miniz nlohmann_json::nlohmann_json)
if(WIN32)
    target_link_libraries(ParamForge.Files PRIVATE gdi32)
endif()
if(PARAMFORGE_BUILD_DESKTOP)
    add_library(ParamForge.Desktop STATIC
        # These candidate codecs are reachable only through the read-only
        # inspection fixture, not the validated release engine/Files library.
        src/desktop/analytic_nc_trial.h src/desktop/analytic_nc_trial.cpp
        src/compute/meridian_finish_trial.h src/compute/meridian_finish_trial.cpp
        src/compute/nc_circular_candidate.h src/compute/nc_circular_candidate.cpp
        src/compute/nc_circular_verification.h src/compute/nc_circular_verification.cpp
        src/desktop/analytic_step_view.cpp src/desktop/analytic_step_view.h
        src/desktop/documentation_view.h src/desktop/documentation_view.cpp src/desktop/documentation_steps.cpp
        src/desktop/profile_length_editor.cpp src/desktop/profile_length_editor.h
        src/desktop/profile_dimensions.cpp src/desktop/profile_dimensions.h
        src/desktop/profile_chamfer_list.cpp src/desktop/profile_chamfer_list.h
        src/desktop/route_list.cpp src/desktop/route_list.h
        src/desktop/profile_view.cpp src/desktop/profile_view.h src/desktop/profile_section.cpp src/desktop/profile_section.h
        src/desktop/profile_measures.cpp src/desktop/profile_measures.h
        src/desktop/profile_boring_tool.cpp src/desktop/profile_tools.cpp src/desktop/profile_tools.h
        src/desktop/tool_table.cpp src/desktop/tool_table.h
        src/desktop/tool_pages.cpp src/desktop/tool_pages.h
        src/desktop/tool_catalog.cpp src/desktop/tool_catalog.h
        src/desktop/tool_catalog_editor.cpp src/desktop/decimal_edit.h
        src/desktop/cut_preview.h src/desktop/cut_preview.cpp
        src/desktop/tool_sketch.cpp src/desktop/tool_sketch.h
        src/desktop/tool_illustration.cpp src/desktop/tool_illustration.h
        src/desktop/window.h src/desktop/part_view.h src/desktop/process_view.h
        src/desktop/inspection_view.h src/desktop/part_3d.h src/desktop/controls.h
        src/desktop/window.cpp src/desktop/window_projects.cpp src/desktop/window_export.cpp
        src/desktop/part_view.cpp
        src/desktop/navigation_sidebar.cpp src/desktop/navigation_sidebar.h
        src/desktop/process_view.cpp src/desktop/inspection_view.cpp src/desktop/trajectory_canvas.cpp
        src/desktop/machining_tree.cpp src/desktop/machining_tree.h
        src/desktop/nc_playback.cpp src/desktop/nc_playback.h
        src/desktop/part_3d.cpp src/desktop/controls.cpp
        src/desktop/theme.h src/desktop/theme.cpp src/desktop/control_frame.h src/desktop/control_frame.cpp
        src/desktop/drawing.h src/desktop/drawing.cpp
        src/desktop/section_dimensions.h src/desktop/section_dimensions.cpp
        src/desktop/numeric_edit.h src/desktop/numeric_edit.cpp
        src/desktop/parameter_row.h src/desktop/parameter_row.cpp
        src/desktop/dimension_panel.h src/desktop/dimension_panel.cpp
        src/desktop/dimension_pane.h src/desktop/dimension_pane.cpp
        src/desktop/dimension_flyout.h src/desktop/dimension_flyout.cpp
        src/desktop/setup_drawing.h src/desktop/setup_drawing.cpp)
    target_link_libraries(ParamForge.Desktop PUBLIC ParamForge.Files Qt6::Widgets Qt6::OpenGLWidgets Qt6::Concurrent)
    add_executable(ParamForge WIN32 src/desktop/main.cpp)
    if(WIN32)
        enable_language(RC)
        target_sources(ParamForge PRIVATE src/resources/paramforge.rc)
    endif()
    target_link_libraries(ParamForge PRIVATE ParamForge.Desktop)
    set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT ParamForge)
endif()
if(BUILD_TESTING)
    add_executable(ParamForge.Tests tests/core_tests.cpp)
    target_link_libraries(ParamForge.Tests PRIVATE ParamForge.Files Qt6::Test miniz)
    if(WIN32)
        target_sources(ParamForge.Tests PRIVATE src/files/qualified_arc_kit.h src/files/qualified_arc_kit.cpp
            tests/offline_arc_qualification_tests.inc)
        target_compile_definitions(ParamForge.Tests PRIVATE PARAMFORGE_OFFLINE_QUALIFICATION_TESTS)
        target_compile_definitions(ParamForge.Files PRIVATE PARAMFORGE_OFFLINE_QUALIFICATION_TESTS)
        target_link_libraries(ParamForge.Tests PRIVATE ParamForge.OfflineQualification)
    endif()
    add_test(NAME core COMMAND ParamForge.Tests)
    if(PARAMFORGE_BUILD_DESKTOP)
        add_executable(ParamForge.UiTests tests/ui_tests.cpp tests/final_tabs_capture.inc)
        target_link_libraries(ParamForge.UiTests PRIVATE ParamForge.Desktop Qt6::Test miniz)
        add_test(NAME ui COMMAND ParamForge.UiTests)
    endif()
endif()
if(WIN32)
    foreach(target ParamForge ParamForge.Tests ParamForge.UiTests)
        if(TARGET ${target})
            add_custom_command(TARGET ${target} POST_BUILD
                COMMAND Qt6::windeployqt
                    "$<IF:$<CONFIG:Debug>,--debug,--release>"
                    --no-compiler-runtime --no-translations --no-quick-import
                    --skip-plugin-types generic,networkinformation,tls
                    "$<TARGET_FILE:${target}>"
                COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${target}>/translations"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "$<TARGET_FILE_DIR:Qt6::qmake>/../translations/qtbase_ru.qm"
                    "$<TARGET_FILE_DIR:${target}>/translations/qtbase_ru.qm"
                VERBATIM)
        endif()
    endforeach()
endif()
if(MSVC)
    foreach(target ParamForge.Core ParamForge.Files ParamForge.Desktop ParamForge ParamForge.Tests ParamForge.UiTests)
        if(TARGET ${target})
        target_compile_options(${target} PRIVATE /utf-8 /W4 /permissive-)
        target_compile_definitions(${target} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        endif()
    endforeach()
endif()
foreach(target ParamForge.Core ParamForge.Files ParamForge.Desktop ParamForge ParamForge.Tests ParamForge.UiTests)
    if(TARGET ${target})
        get_target_property(project_sources ${target} SOURCES)
        source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}" FILES ${project_sources})
    endif()
endforeach()
set_target_properties(ParamForge.Core ParamForge.Files PROPERTIES FOLDER "Libraries")
if(TARGET ParamForge.Desktop)
    set_property(TARGET ParamForge.Desktop PROPERTY FOLDER "Libraries")
endif()
if(TARGET ParamForge.Tests)
    set_property(TARGET ParamForge.Tests PROPERTY FOLDER "Tests")
endif()
if(TARGET ParamForge.UiTests)
    set_property(TARGET ParamForge.UiTests PROPERTY FOLDER "Tests")
endif()
set_property(TARGET miniz PROPERTY FOLDER "Dependencies")
