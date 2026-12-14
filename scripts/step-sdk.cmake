# Build the CAD reader dependency once for Debug, Release and Checks. The reader
# has its own process and always uses the Release CRT of this SDK.
cmake_minimum_required(VERSION 3.24)
file(MAKE_DIRECTORY "${CACHE_DIR}")
file(LOCK "${CACHE_DIR}/occt.lock" TIMEOUT 1800)
set(sdk "${CACHE_DIR}/occt-sdk-8.0.1")
if(EXISTS "${sdk}/.complete")
    return()
endif()
set(archive "${CACHE_DIR}/occt-8.0.1-source.tar.gz")
set(sha 6297cc55a1720523a437c54d07dc16b9da8c5f5ab5800da3c6ebded568d53c18)
if(EXISTS "${archive}")
    file(SHA256 "${archive}" actual)
endif()
if(NOT actual STREQUAL sha)
    file(DOWNLOAD https://codeload.github.com/Open-Cascade-SAS/OCCT/tar.gz/refs/tags/V8.0.1
         "${archive}" EXPECTED_HASH SHA256=${sha} TLS_VERIFY ON SHOW_PROGRESS)
endif()
set(source "${CACHE_DIR}/OCCT-8.0.1")
if(NOT EXISTS "${source}/src/DataExchange/TKDESTEP/STEPControl/STEPControl_Reader.hxx")
    file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${CACHE_DIR}")
endif()
set(options)
foreach(module FoundationClasses ModelingData ModelingAlgorithms Visualization ApplicationFramework DataExchange Draw)
    list(APPEND options "-DBUILD_MODULE_${module}=OFF")
endforeach()
foreach(feature FREETYPE TBB FREEIMAGE OPENVR FFMPEG TK OPENGL DRACO RAPIDJSON)
    list(APPEND options "-DUSE_${feature}=OFF")
endforeach()
set(binary "${CACHE_DIR}/occt-native")
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${source}" -B "${binary}" -G Ninja
    "-DCMAKE_MAKE_PROGRAM=${NINJA}" -DCMAKE_BUILD_TYPE=Release "-DCMAKE_CXX_FLAGS=/utf-8 /EHsc" -DCMAKE_C_FLAGS=/utf-8
    "-DINSTALL_DIR=${sdk}" -DINSTALL_DIR_BIN=bin -DINSTALL_DIR_LIB=lib -DINSTALL_DIR_INCLUDE=include/opencascade
    -DINSTALL_DIR_CMAKE=cmake -DBUILD_ADDITIONAL_TOOLKITS=TKDESTEP -DBUILD_USE_PCH=ON ${options}
    COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${binary}" --target install --parallel 8
    OUTPUT_FILE "${CACHE_DIR}/occt-build.log" COMMAND_ERROR_IS_FATAL ANY)
file(WRITE "${sdk}/.complete" "${sha}\n")
