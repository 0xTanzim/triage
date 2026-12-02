cmake_minimum_required(VERSION 3.30)
project(triage VERSION 1.0.0 LANGUAGES CXX)

# The v2 product targets C++26 unconditionally. This is a deliberate product
# decision, not an opt-in experiment: the rebuild uses the current standard
# library and the toolchain floor is GCC 16 / Clang 20 or newer.
set(TRIAGE_CXX_STANDARD 26 CACHE STRING "C++ standard required by the v2 product")
if(NOT "cxx_std_${TRIAGE_CXX_STANDARD}" IN_LIST CMAKE_CXX_COMPILE_FEATURES)
  message(FATAL_ERROR
    "triage v2 requires C++${TRIAGE_CXX_STANDARD}; this compiler/CMake does not provide "
    "cxx_std_${TRIAGE_CXX_STANDARD}. Use GCC 16+ and CMake 3.30+.")
endif()
set(CMAKE_CXX_STANDARD ${TRIAGE_CXX_STANDARD})
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(TRIAGE_BUILD_TESTS "Build the test suite" ON)
option(TRIAGE_STRICT "Enable the full warning matrix (CI)" OFF)
option(TRIAGE_FORCE_FALLBACKS "Disable all optional modern C++ features" OFF)
set(TRIAGE_SANITIZE "none" CACHE STRING "Sanitizer to enable: none|address|undefined|thread")

find_package(Threads REQUIRED)

# Exactly one platform backend is compiled into the shared code. The previous
# recursive glob picked up every src/*.cpp, so a second platform directory
# would have linked two adapters into one binary.
set(TRIAGE_SOURCES "")
foreach(dir app cli compat core domain input parsers render sampling terminal)
  file(GLOB _sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/${dir}/*.cpp")
  list(APPEND TRIAGE_SOURCES ${_sources})
endforeach()
file(GLOB TRIAGE_PLATFORM_SHARED CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/*.cpp")
list(APPEND TRIAGE_SOURCES ${TRIAGE_PLATFORM_SHARED})
file(GLOB TRIAGE_PLATFORM_BACKEND CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/linux/*.cpp")
if(NOT TRIAGE_PLATFORM_BACKEND)
  message(FATAL_ERROR "No platform backend sources found under src/platform/<os>/")
endif()
list(APPEND TRIAGE_SOURCES ${TRIAGE_PLATFORM_BACKEND})

add_library(triage_core STATIC ${TRIAGE_SOURCES})
target_include_directories(triage_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_definitions(triage_core PUBLIC TRIAGE_CXX_STANDARD=${TRIAGE_CXX_STANDARD})
target_link_libraries(triage_core PUBLIC Threads::Threads ${CMAKE_DL_LIBS})

add_executable(triage src/main.cpp)
target_link_libraries(triage PRIVATE triage_core)

set(TRIAGE_WARNINGS
  -Wall -Wextra -Wpedantic
  -Wshadow -Wformat=2 -Werror=format-security -Wundef
  -Wimplicit-fallthrough -Wextra-semi -Wnon-virtual-dtor
)

set(TRIAGE_HARDENING
  -fstack-protector-strong
  -fstack-clash-protection
  -ftrivial-auto-var-init=zero
  $<$<NOT:$<CONFIG:Debug>>:-D_FORTIFY_SOURCE=3>
)

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  list(APPEND TRIAGE_HARDENING -D_GLIBCXX_ASSERTIONS)
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  list(APPEND TRIAGE_HARDENING -D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST)
endif()

if(TRIAGE_STRICT)
  list(APPEND TRIAGE_WARNINGS
    -Werror -Wconversion -Wsign-conversion -Wold-style-cast
    -Wcast-align -Wdouble-promotion -Wuseless-cast
    -Wunused-const-variable -Wmissing-declarations)
endif()

target_compile_definitions(triage_core PRIVATE $<$<CONFIG:Debug>:TRIAGE_DEBUG_FAULTS=1>)
target_compile_options(triage_core PRIVATE ${TRIAGE_WARNINGS} ${TRIAGE_HARDENING})
target_compile_definitions(triage PRIVATE $<$<CONFIG:Debug>:TRIAGE_DEBUG_FAULTS=1>)
target_compile_options(triage PRIVATE ${TRIAGE_WARNINGS} ${TRIAGE_HARDENING})

if(TRIAGE_FORCE_FALLBACKS)
  target_compile_definitions(triage_core PUBLIC TRIAGE_FORCE_FALLBACKS=1)
endif()

if(DEFINED ENV{TRIAGE_SANITIZER_LIB_DIR})
  set(TRIAGE_SANITIZER_DIR "$ENV{TRIAGE_SANITIZER_LIB_DIR}")
endif()
if(TRIAGE_SANITIZER_DIR)
  target_link_directories(triage_core PUBLIC "${TRIAGE_SANITIZER_DIR}")
  target_link_options(triage_core PUBLIC "-Wl,-rpath,${TRIAGE_SANITIZER_DIR}")
endif()

if(NOT TRIAGE_SANITIZE STREQUAL "none")
  set(_san_flags -fsanitize=${TRIAGE_SANITIZE} -fno-omit-frame-pointer -g)
  if(TRIAGE_SANITIZE STREQUAL "undefined")
    list(APPEND _san_flags -fno-sanitize-recover=all)
  endif()
  target_compile_options(triage_core PUBLIC ${_san_flags})
  target_link_options(triage_core PUBLIC -fsanitize=${TRIAGE_SANITIZE})
  target_compile_options(triage PRIVATE ${_san_flags})
  target_link_options(triage PRIVATE -fsanitize=${TRIAGE_SANITIZE})
endif()

if(TRIAGE_BUILD_TESTS)
  enable_testing()
  file(GLOB_RECURSE TRIAGE_TEST_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp")
  add_executable(triage_tests ${TRIAGE_TEST_SOURCES})
  target_link_libraries(triage_tests PRIVATE triage_core)
  target_include_directories(triage_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests")
  target_compile_definitions(triage_tests PRIVATE
    VT_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
    VT_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_compile_options(triage_tests PRIVATE ${TRIAGE_WARNINGS} ${TRIAGE_HARDENING})
  add_test(NAME unit COMMAND triage_tests)
endif()

add_custom_target(print_features
  COMMAND triage --version
  DEPENDS triage
  COMMENT "Prints version and active feature set")
