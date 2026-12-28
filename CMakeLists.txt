# SPDX-License-Identifier: MIT
#
# hdslave Spirals, a frequency-shifting echo for sp16plugins (SPEC 0.2).
#
#   Desktop:  cmake -S . -B build && cmake --build build && ctest --test-dir build
#   The unit: cmake -S . -B build-unit -DCMAKE_TOOLCHAIN_FILE=cmake/sp16plugins-unit.cmake && cmake --build build-unit
#   Its ZIP:  cmake --build build-unit --target sp16-zip
cmake_minimum_required(VERSION 3.16)
project(Spirals VERSION 0.2.1 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# No fused multiply-adds, in the tests' own signals neither: the SP-16 has none, and its sound must be the same to the bit.
add_compile_options(-ffp-contract=off)

include(cmake/sp16plugins.cmake)

set(SPIRALS_DSP src/dsp/engine.cpp src/dsp/laws.cpp)

# The file name is part of what a project may store (SPEC 1.5): keep it in every release.
sp16plugins_add_plugin(Spirals
  ${SPIRALS_DSP}
  src/canvas.cpp
  src/entry.cpp
  src/params.cpp
  src/plugin_base.cpp
  src/presets.cpp
  src/screen.cpp
  src/spirals.cpp)
target_compile_definitions(Spirals PRIVATE SPIRALS_VERSION="${PROJECT_VERSION}")
target_compile_options(Spirals PRIVATE -Wall -Wextra -Wno-unused-parameter)

if(SP16PLUGINS_UNIT)
  # Leave the full symbol table out of the release: clap_entry is in the dynamic one.
  target_link_options(Spirals PRIVATE "LINKER:--strip-all")
  add_custom_target(sp16-zip
    COMMAND sh "${CMAKE_CURRENT_SOURCE_DIR}/package.sh" "$<TARGET_FILE:Spirals>" "${CMAKE_CURRENT_SOURCE_DIR}/release-docs"
            "${CMAKE_CURRENT_BINARY_DIR}/Spirals-${PROJECT_VERSION}-SP-16.zip"
    VERBATIM)
  add_dependencies(sp16-zip Spirals)
endif()

enable_testing()

add_executable(spirals-dsp-test tests/dsp_test.cpp src/canvas.cpp ${SPIRALS_DSP})
target_include_directories(spirals-dsp-test PRIVATE src)
target_compile_options(spirals-dsp-test PRIVATE -Wall -Wextra)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  # Variables nobody set hold NaN instead of whatever was there, so using one shows.
  target_compile_options(spirals-dsp-test PRIVATE -ftrivial-auto-var-init=pattern)
endif()
add_test(NAME dsp COMMAND spirals-dsp-test)

# How clean the sound is, in numbers with limits.
add_executable(spirals-quality tests/quality.cpp ${SPIRALS_DSP})
target_include_directories(spirals-quality PRIVATE src)
target_compile_options(spirals-quality PRIVATE -Wall -Wextra)
if(NOT SP16PLUGINS_UNIT)
  add_test(NAME quality COMMAND spirals-quality)
endif()

add_executable(spirals-plugin-test tests/plugin_test.cpp)
target_include_directories(spirals-plugin-test SYSTEM PRIVATE "${CLAP_INCLUDE_DIR}")
target_include_directories(spirals-plugin-test PRIVATE "${SP16PLUGINS_INCLUDE_DIR}")
find_package(Threads REQUIRED)
target_link_libraries(spirals-plugin-test PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
target_compile_options(spirals-plugin-test PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_compile_definitions(spirals-plugin-test PRIVATE SPIRALS_VERSION="${PROJECT_VERSION}")
add_dependencies(spirals-plugin-test Spirals)
add_test(NAME plugin COMMAND spirals-plugin-test $<TARGET_FILE:Spirals>)
# The sound is locked: every sample of these scenes stays what it is.
add_test(NAME lock COMMAND spirals-plugin-test $<TARGET_FILE:Spirals> --lock "${CMAKE_CURRENT_SOURCE_DIR}/tests/lock-v2.txt")
add_test(NAME legacy-lock COMMAND spirals-plugin-test $<TARGET_FILE:Spirals> --legacy-lock "${CMAKE_CURRENT_SOURCE_DIR}/tests/lock-v2.txt")

# ctest can also run the conformance kit's checker on the plug-in when you tell CMake where it is:
#   cmake -S . -B build -DSP16PLUGINS_CHECK=/path/to/sp16plugins-check
set(SP16PLUGINS_CHECK "" CACHE FILEPATH "The conformance kit's sp16plugins-check, to run it with ctest")
if(SP16PLUGINS_CHECK)
  if(APPLE)
    set(_clap "$<TARGET_BUNDLE_DIR:Spirals>")
  else()
    set(_clap "$<TARGET_FILE:Spirals>")
  endif()
  add_test(NAME sp16plugins-check COMMAND ${SP16PLUGINS_CHECK} -j 3 ${_clap})
endif()
