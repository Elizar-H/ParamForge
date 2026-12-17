cmake_minimum_required(VERSION 3.24)

# Also build the computation target from a package-free, standalone build tree.
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    if(CMAKE_HOST_WIN32)
        # Preserve localized MSVC /showIncludes tokens in the Ninja dependency log.
        execute_process(COMMAND cmd.exe /d /c "chcp 65001 >nul")
    endif()
    project(ParamForgeCompute LANGUAGES CXX)
    include(CTest)
endif()

add_library(ParamForge.Compute STATIC
    errors.h
    numerics.h numerics.cpp
    passes.h passes.cpp
    axial_stock.h axial_stock.cpp
    axial_profile.h axial_profile.cpp axial_metric.h
    meridian_curve.h meridian_curve.cpp
    meridian_profile.h meridian_profile.cpp
    meridian_fillet_edit.h meridian_fillet_edit.cpp
    profile_dimensions.h profile_dimensions.cpp
    profile_geometry_validation.h profile_geometry_validation.cpp
    profile_shape_readiness.h profile_shape_readiness.cpp
    legacy_geometry_validation.h legacy_geometry_validation.cpp
    stock_setup.h stock_setup.cpp
    sleeve_readiness.h sleeve_readiness.cpp
    legacy_numeric.h legacy_numeric.cpp
    legacy_tooling.h legacy_tooling.cpp
    legacy_prepare.h legacy_prepare.cpp
    profile_setup.h profile_setup.cpp
    profile_preparation.h profile_preparation.cpp
    profile_process_readiness.h profile_process_readiness.cpp
    profile_prepare.h profile_prepare.cpp
    wire_number.h wire_number.cpp
    tolerance_math.h tolerance_math.cpp
    planned_setup.h native_plan_builder.h transition_metrics.h
    legacy_planning.h legacy_planning.cpp
    profile_plan_input.h profile_plan_input.cpp bore_pass_math.h
    profile_route.h profile_route.cpp profile_route_math.h
    profile_route_defaults.h profile_route_defaults.cpp
    profile_cut_check.h profile_cut_check.cpp
    generation.h generation.cpp
    profile_planning.h profile_planning.cpp
    nc_plan.h nc_words.h nc_words.cpp
    nc_verify.h nc_verify.cpp
    nc_post.h nc_post.cpp
    sha256.h sha256.cpp)
include("${CMAKE_CURRENT_SOURCE_DIR}/legacy_numeric_schema.cmake")
paramforge_embed_legacy_numeric_schema(ParamForge.Compute "${CMAKE_CURRENT_SOURCE_DIR}/../resources/schema.json")
target_compile_features(ParamForge.Compute PUBLIC cxx_std_20)
target_include_directories(ParamForge.Compute PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/..>")
set_target_properties(ParamForge.Compute PROPERTIES FOLDER "Libraries"
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF CXX_EXTENSIONS OFF)

if(MSVC)
    target_compile_options(ParamForge.Compute PRIVATE /utf-8 /W4 /permissive-)
endif()

if(BUILD_TESTING)
    # An explicitly isolated engineering qualification, not the desktop
    # release engine, schema, or an authorization to run a machine.
    add_library(ParamForge.OfflineQualification STATIC
        nc_circular_candidate.h nc_circular_candidate.cpp
        nc_circular_verification.h nc_circular_verification.cpp
        meridian_finish_trial.h meridian_finish_trial.cpp
        qualified_arc_job.h
        qualified_arc_identity.h qualified_arc_identity.cpp
        qualified_arc_post.h qualified_arc_post.cpp
        qualified_arc_verify.h qualified_arc_verify.cpp
        qualified_arc_plan.h qualified_arc_plan.cpp
        qualified_arc_clearance.h qualified_arc_clearance.cpp)
    target_link_libraries(ParamForge.OfflineQualification PUBLIC ParamForge.Compute)
    set_target_properties(ParamForge.OfflineQualification PROPERTIES FOLDER "Tests"
        AUTOMOC OFF AUTOUIC OFF AUTORCC OFF CXX_EXTENSIONS OFF)
    add_executable(ParamForge.Compute.Tests
        ../../tests/compute/compute_tests.cpp
        ../../tests/compute/geometry_tests.inc
        ../../tests/compute/meridian_curve_tests.inc
        ../../tests/compute/meridian_profile_tests.inc
        ../../tests/compute/meridian_fillet_edit_tests.inc
        ../../tests/compute/meridian_finish_trial_tests.inc
        ../../tests/compute/profile_dimensions_tests.inc
        ../../tests/compute/stock_setup_tests.inc
        ../../tests/compute/sleeve_readiness_tests.inc
        ../../tests/compute/tolerance_math_tests.inc
        ../../tests/compute/nc_words_tests.inc
        ../../tests/compute/profile_setup_tests.inc
        ../../tests/compute/nc_post_tests.inc
        ../../tests/compute/nc_verify_tests.inc
        ../../tests/compute/linear_rejects_arcs_tests.inc
        ../../tests/compute/nc_circular_candidate_tests.inc
        ../../tests/compute/nc_circular_verification_tests.inc
        ../../tests/compute/qualified_arc_post_tests.inc
        ../../tests/compute/qualified_arc_verify_tests.inc
        ../../tests/compute/qualified_arc_plan_tests.inc
        ../../tests/compute/qualified_arc_clearance_tests.inc
        ../../tests/compute/nc_verify_context_tests.inc
        ../../tests/compute/legacy_wire_e2e_tests.inc
        ../../tests/compute/legacy_tooling_tests.inc
        ../../tests/compute/raw_legacy_preparation_tests.inc
        ../../tests/compute/profile_geometry_validation_tests.inc
        ../../tests/compute/profile_shape_readiness_tests.inc
        ../../tests/compute/legacy_geometry_validation_tests.inc
        ../../tests/compute/profile_route_tests.inc
        ../../tests/compute/profile_route_defaults_tests.inc
        ../../tests/compute/bore_pass_math_tests.inc
        ../../tests/compute/profile_cut_check_tests.inc
        ../../tests/compute/profile_prepared_e2e_tests.inc
        ../../tests/compute/profile_fixture_release_tests.inc
        ../../tests/compute/profile_preparation_tests.inc
        ../../tests/compute/profile_process_readiness_tests.inc
        ../../tests/compute/raw_profile_preparation_tests.inc
        ../../tests/compute/prepared_timing_guards_tests.inc
        ../../tests/compute/fixtures/profile_step_fixtures.h
        ../../tests/compute/fixtures/profile_plan_oracle.h)
    target_link_libraries(ParamForge.Compute.Tests PRIVATE ParamForge.OfflineQualification)
    set_target_properties(ParamForge.Compute.Tests PROPERTIES FOLDER "Tests"
        AUTOMOC OFF AUTOUIC OFF AUTORCC OFF CXX_EXTENSIONS OFF)
    if(MSVC)
        target_compile_options(ParamForge.OfflineQualification PRIVATE /utf-8 /W4 /permissive-)
        target_compile_options(ParamForge.Compute.Tests PRIVATE /utf-8 /W4 /permissive-)
    endif()
    add_test(NAME compute COMMAND ParamForge.Compute.Tests)
endif()
