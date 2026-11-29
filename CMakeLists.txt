cmake_minimum_required(VERSION 3.20)
project(radiomanager VERSION 0.2.0 LANGUAGES C CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
if(NOT WIN32)
    message(FATAL_ERROR "Targets Windows. On Linux use -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake")
endif()

add_compile_definitions(_WIN32_WINNT=0x0A00 WIN32_LEAN_AND_MEAN NOMINMAX)
if(MSVC)
    message(FATAL_ERROR "Build with llvm-mingw (clang), as the other FH2 mods are.")
else()
    add_compile_options(-Wall -Wno-missing-field-initializers -fms-extensions)
    add_compile_options("$<$<CONFIG:Release>:-O2;-ffunction-sections;-fdata-sections>")
    add_link_options("$<$<CONFIG:Release>:-Wl,--gc-sections;-s>")
    add_link_options(-static)
endif()

# The FH2 Mod Platform (git submodule): fh2mod.h, and the platform DLLs the zip ships.
add_subdirectory(platform)
configure_file(cmake/version.h.in ${CMAKE_BINARY_DIR}/generated/fh2_version.h)

# The mod: fh2-mods\RadioManager.dll. Media Foundation decodes the stations' music, the shell reads its tags and
# WIC the stations' icons.
add_library(radiomanager SHARED src/radiomanager.cpp src/version.rc)
target_include_directories(radiomanager PRIVATE ${CMAKE_BINARY_DIR}/generated)
target_link_libraries(radiomanager PRIVATE fh2mod_api mfplat mfreadwrite mfuuid propsys shell32 windowscodecs uuid ole32)
set_target_properties(radiomanager PROPERTIES OUTPUT_NAME RadioManager PREFIX "")
set_source_files_properties(src/version.rc PROPERTIES OBJECT_DEPENDS
    "${CMAKE_BINARY_DIR}/generated/fh2_version.h;${CMAKE_SOURCE_DIR}/src/icon/HUD_RadioIcon_Horizon_Deep.swatchbin")

# The stations' text and icons' self-checks: cmake -DRADIOMANAGER_TESTS=ON, then build\station_test.exe [game media folder]
option(RADIOMANAGER_TESTS "Build the tests" OFF)
if(RADIOMANAGER_TESTS)
    add_executable(station_test tests/station_test.cpp)
    target_include_directories(station_test PRIVATE src)
    # The DLL against a fake platform: build\harness.exe build\RadioManager.dll <the game's exe>
    add_executable(harness tests/harness.cpp)
    target_link_libraries(harness PRIVATE fh2mod_api)
    target_include_directories(harness PRIVATE src)
    # The icon encoder: build\icon_test.exe <196x96 raw RGBA> <a game radio icon .swatchbin> <out .swatchbin>
    add_executable(icon_test tests/icon_test.cpp)
    target_include_directories(icon_test PRIVATE src)
endif()
