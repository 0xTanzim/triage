cmake_minimum_required(VERSION 3.28)
project(vitals VERSION 0.1.0 LANGUAGES CXX)

# C++23 is the portability floor: CI's ubuntu-24.04 ships GCC 13 / CMake 3.28,
# which cannot compile C++26. C++26 is opt-in for toolchains that can:
#   cmake -DVITALS_CXX_STANDARD=26 ...
# CMake only implemented cxx_std_26 in 3.30, and older CMake would silently
# accept the request, so both the version and the feature list are checked.
set(VITALS_CXX_STANDARD 23 CACHE STRING "C++ standard: 23 (floor) or 26 (opt-in)")
if(VITALS_CXX_STANDARD EQUAL 26)
  if(CMAKE_VERSION VERSION_LESS 3.30 OR NOT "cxx_std_26" IN_LIST CMAKE_CXX_COMPILE_FEATURES)
    message(STATUS "C++26 requested but unsupported by this toolchain; staying on C++23")
    set(VITALS_CXX_STANDARD 23)
  endif()
endif()
set(CMAKE_CXX_STANDARD ${VITALS_CXX_STANDARD})
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(VITALS_BUILD_TESTS "Build the test suite" ON)
option(VITALS_STRICT "Enable the full warning matrix (CI)" OFF)
option(VITALS_FORCE_FALLBACKS "Disable all optional modern C++ features" OFF)
set(VITALS_SANITIZE "none" CACHE STRING "Sanitizer to enable: none|address|undefined|thread")

find_package(Threads REQUIRED)

# Exactly one platform backend is compiled into the shared code. The previous
# recursive glob picked up every src/*.cpp, so a second platform directory
# would have linked two adapters into one binary.
set(VITALS_SOURCES "")
foreach(dir app cli compat domain parsers render sampling terminal)
  file(GLOB _sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/${dir}/*.cpp")
  list(APPEND VITALS_SOURCES ${_sources})
endforeach()
file(GLOB VITALS_PLATFORM_SHARED CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/*.cpp")
list(APPEND VITALS_SOURCES ${VITALS_PLATFORM_SHARED})
file(GLOB VITALS_PLATFORM_BACKEND CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/linux/*.cpp")
if(NOT VITALS_PLATFORM_BACKEND)
  message(FATAL_ERROR "No platform backend sources found under src/platform/<os>/")
endif()
list(APPEND VITALS_SOURCES ${VITALS_PLATFORM_BACKEND})

add_library(vitals_core STATIC ${VITALS_SOURCES})
target_include_directories(vitals_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(vitals_core PUBLIC Threads::Threads)

add_executable(vitals src/main.cpp)
target_link_libraries(vitals PRIVATE vitals_core)

set(VITALS_WARNINGS
  -Wall -Wextra -Wpedantic
  -Wshadow -Wformat=2 -Wundef
  -Wimplicit-fallthrough -Wextra-semi -Wnon-virtual-dtor
)

if(VITALS_STRICT)
  list(APPEND VITALS_WARNINGS
    -Werror -Wconversion -Wsign-conversion -Wold-style-cast
    -Wcast-align -Wdouble-promotion -Wuseless-cast)
endif()

target_compile_definitions(vitals_core PRIVATE $<$<CONFIG:Debug>:VITALS_DEBUG_FAULTS=1>)
target_compile_options(vitals_core PRIVATE ${VITALS_WARNINGS})
target_compile_definitions(vitals PRIVATE $<$<CONFIG:Debug>:VITALS_DEBUG_FAULTS=1>)
target_compile_options(vitals PRIVATE ${VITALS_WARNINGS})

if(VITALS_FORCE_FALLBACKS)
  target_compile_definitions(vitals_core PUBLIC VITALS_FORCE_FALLBACKS=1)
endif()

if(DEFINED ENV{VITALS_SANITIZER_LIB_DIR})
  target_link_directories(vitals_core PUBLIC "$ENV{VITALS_SANITIZER_LIB_DIR}")
  target_link_options(vitals_core PUBLIC "-Wl,-rpath,$ENV{VITALS_SANITIZER_LIB_DIR}")
endif()

if(NOT VITALS_SANITIZE STREQUAL "none")
  target_compile_options(vitals_core PUBLIC -fsanitize=${VITALS_SANITIZE} -fno-omit-frame-pointer -g)
  target_link_options(vitals_core PUBLIC -fsanitize=${VITALS_SANITIZE})
  target_compile_options(vitals PRIVATE -fsanitize=${VITALS_SANITIZE} -fno-omit-frame-pointer -g)
  target_link_options(vitals PRIVATE -fsanitize=${VITALS_SANITIZE})
endif()

if(VITALS_BUILD_TESTS)
  enable_testing()
  file(GLOB_RECURSE VITALS_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp")
  add_executable(vitals_tests ${VITALS_TEST_SOURCES})
  target_link_libraries(vitals_tests PRIVATE vitals_core)
  target_include_directories(vitals_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests")
  target_compile_definitions(vitals_tests PRIVATE
    VT_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
    VT_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src"
    VT_BINARY_PATH="$<TARGET_FILE:vitals>")
  target_compile_options(vitals_tests PRIVATE ${VITALS_WARNINGS})
  add_test(NAME unit COMMAND vitals_tests)
endif()

add_custom_target(print_features
  COMMAND vitals --version
  DEPENDS vitals
  COMMENT "Prints version and active feature set")
