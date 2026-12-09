# CMake build for neQsim: the simulation engine, the application core, the
# neqsim command-line tool, the demos, the benchmark and the test programs.
# The Makefile remains the quick way to build on Linux; CMake is the build
# for every platform and for the installers.
#
#   cmake -B build/cmake -G Ninja -DCMAKE_BUILD_TYPE=Release
#   cmake --build build/cmake
#   ctest --test-dir build/cmake
#
# Options:
#   NEQSIM_CPU_TARGET   native (default): every instruction set of this CPU.
#                       x86-64-v3: AVX2 + FMA, for installers that run on
#                       any CPU from about 2015 on.
#                       dispatch: runs on any CPU of the architecture;
#                       on x86-64 the SIMD kernels are built for AVX2 + FMA
#                       on their own and used when the CPU has them. Use
#                       this for installers.
#                       portable: no CPU-specific instructions (scalar
#                       kernels only).
#   NEQSIM_SANITIZE     address + undefined-behaviour sanitizers (GCC/Clang).
#   NEQSIM_BUILD_TESTS  the test programs and CTest (default ON).
#   NEQSIM_BUILD_GUI    the desktop application, if Qt 6 is found.
#   NEQSIM_DEPLOY_QT    bundle Qt into the install (on by default on
#                       Windows and macOS, for the installers).
#
# Installers (see packaging/ and docs/installing.md):
#   cmake --preset package && cmake --build --preset package
#   cd build/package && cpack

cmake_minimum_required(VERSION 3.21)

project(neqsim
  VERSION 1.0.0
  DESCRIPTION "State-vector quantum circuit and annealing simulator"
  LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(NEQSIM_CPU_TARGET "native" CACHE STRING
  "Instruction sets to compile for: native, x86-64-v3, dispatch or portable")
set_property(CACHE NEQSIM_CPU_TARGET PROPERTY STRINGS
  native x86-64-v3 dispatch portable)
option(NEQSIM_SANITIZE "Build with address and undefined-behaviour sanitizers" OFF)
option(NEQSIM_BUILD_TESTS "Build the test programs" ON)
option(NEQSIM_BUILD_GUI "Build the neqsim-studio desktop application" ON)
if(WIN32 OR APPLE)
  set(neqsim_deploy_default ON)
else()
  set(neqsim_deploy_default OFF)
endif()
option(NEQSIM_DEPLOY_QT
  "Copy Qt into the installed application (Windows and macOS installers)"
  ${neqsim_deploy_default})

include(GNUInstallDirs)

# ------------------------------------------------------------ compiler flags
add_library(neqsim_options INTERFACE)
target_include_directories(neqsim_options INTERFACE
  ${CMAKE_CURRENT_SOURCE_DIR}/include)

if(MSVC)
  target_compile_options(neqsim_options INTERFACE /W4 /permissive- /utf-8
    /Zc:__cplusplus)
  target_compile_definitions(neqsim_options INTERFACE
    _CRT_SECURE_NO_WARNINGS NOMINMAX)
else()
  target_compile_options(neqsim_options INTERFACE
    -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion)
endif()

set(neqsim_cpu_flags "")
if(NEQSIM_CPU_TARGET STREQUAL "native")
  if(MSVC)
    # MSVC has no "native"; AVX2 is the instruction set the kernels use.
    set(neqsim_cpu_flags /arch:AVX2)
  elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64|ARM64"
         AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    set(neqsim_cpu_flags -mcpu=native)
  else()
    set(neqsim_cpu_flags -march=native)
  endif()
elseif(NEQSIM_CPU_TARGET STREQUAL "x86-64-v3")
  if(MSVC)
    set(neqsim_cpu_flags /arch:AVX2)
  else()
    set(neqsim_cpu_flags -march=x86-64-v3)
  endif()
elseif(NEQSIM_CPU_TARGET STREQUAL "dispatch")
  # Compiler flags stay generic; see NEQSIM_SIMD_DISPATCH below.
elseif(NOT NEQSIM_CPU_TARGET STREQUAL "portable")
  message(FATAL_ERROR
    "NEQSIM_CPU_TARGET must be native, x86-64-v3, dispatch or portable, "
    "got '${NEQSIM_CPU_TARGET}'")
endif()
target_compile_options(neqsim_options INTERFACE ${neqsim_cpu_flags})

if(NEQSIM_SANITIZE)
  if(MSVC)
    message(FATAL_ERROR "NEQSIM_SANITIZE needs GCC or Clang")
  endif()
  set(neqsim_sanitize_flags -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_compile_options(neqsim_options INTERFACE ${neqsim_sanitize_flags})
  target_link_options(neqsim_options INTERFACE ${neqsim_sanitize_flags})
endif()

# OpenMP. MSVC's own runtime is OpenMP 2.0 only; the LLVM runtime it ships
# supports the newer features. On macOS, Apple Clang needs Homebrew's libomp.
if(MSVC)
  set(OpenMP_RUNTIME_MSVC llvm)
endif()
if(APPLE AND NOT DEFINED OpenMP_ROOT)
  foreach(prefix /opt/homebrew/opt/libomp /usr/local/opt/libomp)
    if(EXISTS ${prefix})
      set(OpenMP_ROOT ${prefix})
      break()
    endif()
  endforeach()
endif()
find_package(OpenMP COMPONENTS CXX)
if(OpenMP_CXX_FOUND)
  target_link_libraries(neqsim_options INTERFACE OpenMP::OpenMP_CXX)
else()
  message(WARNING "OpenMP not found: the simulator will run on one core")
endif()

# ------------------------------------------------------------ build identity
find_package(Git QUIET)
set(neqsim_git_commit "unknown")
if(GIT_FOUND AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/.git)
  execute_process(
    COMMAND ${GIT_EXECUTABLE} rev-parse --short HEAD
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    OUTPUT_VARIABLE neqsim_git_commit
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
  execute_process(
    COMMAND ${GIT_EXECUTABLE} status --porcelain --untracked-files=no
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    OUTPUT_VARIABLE neqsim_git_changes
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
  if(neqsim_git_changes)
    string(APPEND neqsim_git_commit "-modified")
  endif()
endif()

string(TOUPPER "${CMAKE_BUILD_TYPE}" neqsim_build_type_upper)
string(JOIN " " neqsim_build_flags
  "${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION},"
  "${CMAKE_BUILD_TYPE}:" ${CMAKE_CXX_FLAGS}
  ${CMAKE_CXX_FLAGS_${neqsim_build_type_upper}} ${neqsim_cpu_flags})
if(OpenMP_CXX_FOUND)
  string(APPEND neqsim_build_flags " OpenMP ${OpenMP_CXX_VERSION}")
endif()
if(NEQSIM_SANITIZE)
  string(APPEND neqsim_build_flags " sanitizers")
endif()

# ------------------------------------------------------------------ libraries
file(GLOB neqsim_engine_sources CONFIGURE_DEPENDS
  ${CMAKE_CURRENT_SOURCE_DIR}/src/quantum/*.cc)
add_library(neqsim_engine STATIC ${neqsim_engine_sources})
target_link_libraries(neqsim_engine PUBLIC neqsim_options)
if(NEQSIM_CPU_TARGET STREQUAL "dispatch" AND
   CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64|x64")
  target_compile_definitions(neqsim_engine PRIVATE NEQSIM_SIMD_DISPATCH)
endif()

file(GLOB neqsim_core_sources CONFIGURE_DEPENDS
  ${CMAKE_CURRENT_SOURCE_DIR}/src/app/*.cc)
add_library(neqsim_core STATIC ${neqsim_core_sources})
target_link_libraries(neqsim_core PUBLIC neqsim_engine)
set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/src/app/build_info.cc
  PROPERTIES COMPILE_DEFINITIONS
  "NEQSIM_VERSION=\"${PROJECT_VERSION}\";NEQSIM_GIT_COMMIT=\"${neqsim_git_commit}\";NEQSIM_BUILD_FLAGS=\"${neqsim_build_flags}\";NEQSIM_CPU_TARGET=\"${NEQSIM_CPU_TARGET}\"")

# ---------------------------------------------------------------- programs
# Each program is the .cc files in its own directory under src/.
function(neqsim_program target directory output_name)
  file(GLOB sources CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/${directory}/*.cc)
  add_executable(${target} ${sources})
  target_link_libraries(${target} PRIVATE neqsim_core)
  set_target_properties(${target} PROPERTIES OUTPUT_NAME ${output_name})
endfunction()

neqsim_program(neqsim neqsim neqsim)
neqsim_program(neqsim_demo neqsim_demo neqsim_demo)
neqsim_program(advanced_demo advanced_demo advanced_demo)
neqsim_program(annealing_demo annealing_demo annealing_demo)
neqsim_program(benchmark benchmark benchmark)


if(NEQSIM_BUILD_TESTS)
  enable_testing()
  file(GLOB test_directories LIST_DIRECTORIES true
    ${CMAKE_CURRENT_SOURCE_DIR}/src/tests/*)
  foreach(test_directory ${test_directories})
    if(EXISTS ${test_directory}/main.cc)
      get_filename_component(area ${test_directory} NAME)
      neqsim_program(test_${area} tests/${area} ${area})
      set_target_properties(test_${area} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/tests)
      add_test(NAME ${area} COMMAND test_${area})
    endif()
  endforeach()
endif()

# ------------------------------------------------------- desktop application
set(neqsim_has_gui OFF)
if(NEQSIM_BUILD_GUI AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/studio/CMakeLists.txt)
  find_package(Qt6 6.2 QUIET COMPONENTS Widgets Svg PrintSupport Concurrent Xml Network)
  if(Qt6_FOUND)
    set(neqsim_has_gui ON)
    if(NEQSIM_DEPLOY_QT AND Qt6_VERSION VERSION_LESS 6.5)
      message(FATAL_ERROR "Bundling Qt into the installer (NEQSIM_DEPLOY_QT) needs "
                          "Qt 6.5 or later; found ${Qt6_VERSION}")
    endif()
  else()
    message(WARNING "Qt 6 not found: neqsim-studio will not be built")
  endif()
endif()

# The command-line tool. On macOS it goes inside the application bundle
# (installed before the bundle is deployed, so its libraries are bundled
# too); elsewhere next to neqsim-studio.
if(APPLE AND neqsim_has_gui)
  install(TARGETS neqsim RUNTIME DESTINATION "neQsim Studio.app/Contents/MacOS")
else()
  install(TARGETS neqsim RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

if(neqsim_has_gui)
  # Typesets the math in the window (LGPL, a separate shared library).
  add_subdirectory(third_party/jkqtmathtext)
  add_subdirectory(src/studio)
endif()

include(packaging/Packaging.cmake)
