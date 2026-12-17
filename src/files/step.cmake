add_executable(ParamForge.Step src/files/step_reader.cpp src/files/step_writer.cpp
    src/files/step_analytic_preview.h src/files/step_analytic_preview.cpp
    src/files/step_analytic_profile.h src/files/step_analytic_profile.cpp
    src/files/step_analytic_writer.h src/files/step_analytic_writer.cpp)
set_target_properties(ParamForge.Step PROPERTIES AUTOMOC OFF AUTORCC OFF
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/cad" FOLDER "Dependencies")
target_link_libraries(ParamForge.Step PRIVATE nlohmann_json::nlohmann_json)
set(cad_libraries TKDESTEP TKXSBase TKPrim TKTopAlgo TKBRep TKGeomBase TKG3d TKMath TKernel)
if(WIN32)
    set(PARAMFORGE_OCCT_ROOT "" CACHE PATH "Optional Open CASCADE 8 release SDK (bin/lib/include/opencascade)")
    set(sdk "${PARAMFORGE_OCCT_ROOT}")
    if(NOT sdk)
        set(cache "${CMAKE_SOURCE_DIR}/build/dependencies")
        execute_process(COMMAND "${CMAKE_COMMAND}" "-DCACHE_DIR=${cache}" "-DNINJA=${CMAKE_MAKE_PROGRAM}"
            -P "${CMAKE_SOURCE_DIR}/scripts/step-sdk.cmake" COMMAND_ERROR_IS_FATAL ANY)
        set(sdk "${cache}/occt-sdk-8.0.1")
    endif()
    target_include_directories(ParamForge.Step SYSTEM PRIVATE "${sdk}/include/opencascade")
    foreach(lib IN LISTS cad_libraries)
        target_link_libraries(ParamForge.Step PRIVATE "${sdk}/lib/${lib}.lib")
    endforeach()
    set_target_properties(ParamForge.Step PROPERTIES MSVC_RUNTIME_LIBRARY MultiThreadedDLL)
    target_compile_definitions(ParamForge.Step PRIVATE _ITERATOR_DEBUG_LEVEL=0 NOMINMAX)
    target_compile_options(ParamForge.Step PRIVATE /utf-8)
    file(GLOB cad_dlls "${sdk}/bin/*.dll")
    add_custom_command(TARGET ParamForge.Step POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${cad_dlls} "${sdk}/LICENSE_LGPL_21.txt" "${sdk}/OCCT_LGPL_EXCEPTION.txt" "$<TARGET_FILE_DIR:ParamForge.Step>" VERBATIM)
else()
    find_package(OpenCASCADE REQUIRED)
    target_include_directories(ParamForge.Step SYSTEM PRIVATE "${OpenCASCADE_INCLUDE_DIR}")
    target_link_libraries(ParamForge.Step PRIVATE ${cad_libraries})
endif()
