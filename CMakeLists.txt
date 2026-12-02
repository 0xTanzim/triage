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
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(TRIAGE_BUILD_TESTS "Build the test suite" ON)
option(TRIAGE_STRICT "Enable the full warning matrix (CI)" OFF)
option(TRIAGE_FORCE_FALLBACKS "Disable all optional modern C++ features" OFF)
option(TRIAGE_LTO "Enable Link-Time Optimization on Release builds" OFF)
option(TRIAGE_BUILD_FUZZERS "Build libFuzzer targets (requires Clang)" OFF)
set(TRIAGE_SANITIZE "none" CACHE STRING "Sanitizer to enable: none|address|undefined|thread")

find_package(Threads REQUIRED)

# Shared compile/hardening interface applied across every layered module target.
add_library(vt_build_options INTERFACE)
target_include_directories(vt_build_options INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_definitions(vt_build_options INTERFACE
  TRIAGE_CXX_STANDARD=${TRIAGE_CXX_STANDARD}
  $<$<CONFIG:Debug>:TRIAGE_DEBUG_FAULTS=1>)

if(TRIAGE_FORCE_FALLBACKS)
  target_compile_definitions(vt_build_options INTERFACE TRIAGE_FORCE_FALLBACKS=1)
endif()

if(MSVC)
  set(TRIAGE_WARNINGS /W4 /permissive- /sdl /we4834 /we4062)
  set(TRIAGE_HARDENING /D_MSVC_STL_HARDENING=1 /GS /guard:cf /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA)
  if(TRIAGE_STRICT)
    list(APPEND TRIAGE_WARNINGS /WX)
  endif()
else()
  set(TRIAGE_WARNINGS
    -Wall -Wextra -Wpedantic
    -Wshadow -Wformat=2 -Werror=format-security -Wundef
    -Wimplicit-fallthrough -Wextra-semi -Wnon-virtual-dtor
  )
  set(TRIAGE_HARDENING
    -fstack-protector-strong
    -fstack-clash-protection
    -ftrivial-auto-var-init=zero
    -fno-math-errno
    $<$<NOT:$<CONFIG:Debug>>:-D_FORTIFY_SOURCE=3>
  )
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64" AND NOT CMAKE_EXE_LINKER_FLAGS MATCHES "-static")
    list(APPEND TRIAGE_HARDENING -fcf-protection=full)
  elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64|ARM64" AND NOT CMAKE_EXE_LINKER_FLAGS MATCHES "-static")
    list(APPEND TRIAGE_HARDENING -mbranch-protection=standard)
  endif()
  if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    list(APPEND TRIAGE_HARDENING -D_GLIBCXX_ASSERTIONS)
    if(TRIAGE_STRICT)
      list(APPEND TRIAGE_WARNINGS
        -Werror -Wconversion -Wsign-conversion -Wold-style-cast
        -Wcast-align -Wdouble-promotion -Wuseless-cast
        -Wunused-const-variable -Wmissing-declarations
        $<$<NOT:$<CONFIG:Debug>>:-Wdangling-pointer=2>)
    endif()
  elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    list(APPEND TRIAGE_HARDENING
      -D_GLIBCXX_ASSERTIONS
      -D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST)
    if(TRIAGE_STRICT)
      list(APPEND TRIAGE_WARNINGS
        -Werror -Wconversion -Wsign-conversion -Wold-style-cast
        -Wcast-align -Wdouble-promotion -Wunused-const-variable
        -Wmissing-declarations -Wdangling)
    endif()
  endif()
endif()

target_compile_options(vt_build_options INTERFACE ${TRIAGE_WARNINGS} ${TRIAGE_HARDENING})

if(TRIAGE_LTO AND NOT MSVC)
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(vt_build_options INTERFACE $<$<CONFIG:Release>:-flto=thin>)
    target_link_options(vt_build_options INTERFACE $<$<CONFIG:Release>:-flto=thin>)
  else()
    target_compile_options(vt_build_options INTERFACE $<$<CONFIG:Release>:-flto=auto>)
    target_link_options(vt_build_options INTERFACE $<$<CONFIG:Release>:-flto=auto>)
  endif()
endif()

if(NOT MSVC AND NOT CMAKE_EXE_LINKER_FLAGS MATCHES "-static")
  target_link_options(vt_build_options INTERFACE
    $<$<CONFIG:Release>:-Wl,-z,relro,-z,now>)
endif()

if(DEFINED ENV{TRIAGE_SANITIZER_LIB_DIR})
  set(TRIAGE_SANITIZER_DIR "$ENV{TRIAGE_SANITIZER_LIB_DIR}")
endif()
if(TRIAGE_SANITIZER_DIR)
  target_link_directories(vt_build_options INTERFACE "${TRIAGE_SANITIZER_DIR}")
  target_link_options(vt_build_options INTERFACE "-Wl,-rpath,${TRIAGE_SANITIZER_DIR}")
endif()

if(NOT TRIAGE_SANITIZE STREQUAL "none")
  set(_san_flags -fsanitize=${TRIAGE_SANITIZE} -fno-omit-frame-pointer -g)
  if(TRIAGE_SANITIZE STREQUAL "undefined")
    list(APPEND _san_flags -fno-sanitize-recover=all)
  endif()
  target_compile_options(vt_build_options INTERFACE ${_san_flags})
  target_link_options(vt_build_options INTERFACE -fsanitize=${TRIAGE_SANITIZE})
endif()

# Strict topological layer targets mirroring the dependency DAG:
#   compat/domain -> parsers -> platform -> sampling -> core -> render -> terminal -> input -> app/cli
function(vt_add_layer_lib target_name dir_name)
  file(GLOB _layer_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/${dir_name}/*.cpp")
  add_library(${target_name} STATIC ${_layer_sources})
  target_link_libraries(${target_name} PRIVATE vt_build_options)
endfunction()

vt_add_layer_lib(vt_compat compat)
vt_add_layer_lib(vt_domain domain)
target_link_libraries(vt_domain PUBLIC vt_compat)

vt_add_layer_lib(vt_parsers parsers)
target_link_libraries(vt_parsers PUBLIC vt_domain)

file(GLOB _platform_shared CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/*.cpp")
file(GLOB _platform_backend CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/linux/*.cpp")
if(NOT _platform_backend)
  message(FATAL_ERROR "No platform backend sources found under src/platform/<os>/")
endif()
add_library(vt_platform STATIC ${_platform_shared} ${_platform_backend})
target_link_libraries(vt_platform PRIVATE vt_build_options ${CMAKE_DL_LIBS} PUBLIC vt_parsers vt_domain)

vt_add_layer_lib(vt_sampling sampling)
target_link_libraries(vt_sampling PUBLIC vt_platform vt_parsers vt_domain Threads::Threads)

vt_add_layer_lib(vt_core core)
target_link_libraries(vt_core PUBLIC vt_sampling vt_domain)

vt_add_layer_lib(vt_render render)
target_link_libraries(vt_render PUBLIC vt_core vt_sampling vt_domain vt_compat)

vt_add_layer_lib(vt_terminal terminal)
target_link_libraries(vt_terminal PUBLIC vt_render vt_domain vt_compat)

vt_add_layer_lib(vt_input input)
target_link_libraries(vt_input PUBLIC vt_terminal vt_render vt_core vt_sampling vt_domain)

vt_add_layer_lib(vt_cli cli)
target_link_libraries(vt_cli PUBLIC vt_render vt_domain)

vt_add_layer_lib(vt_app app)
target_link_libraries(vt_app PUBLIC vt_input vt_terminal vt_render vt_sampling vt_platform vt_domain)

# Umbrella target preserving `triage_core` for executables and tests.
add_library(triage_core INTERFACE)
target_link_libraries(triage_core INTERFACE
  vt_app vt_cli vt_input vt_terminal vt_render vt_core vt_sampling vt_platform vt_parsers vt_domain vt_compat
  vt_build_options)

add_executable(triage src/main.cpp)
target_link_libraries(triage PRIVATE triage_core)
if(NOT MSVC AND NOT CMAKE_EXE_LINKER_FLAGS MATCHES "-static")
  set_target_properties(triage PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()

if(TRIAGE_BUILD_TESTS)
  enable_testing()
  file(GLOB TRIAGE_TEST_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp")
  add_executable(triage_tests ${TRIAGE_TEST_SOURCES})
  target_link_libraries(triage_tests PRIVATE triage_core)
  target_include_directories(triage_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/tests")
  target_compile_definitions(triage_tests PRIVATE
    VT_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
    VT_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src")
  add_test(NAME unit COMMAND triage_tests)
endif()

if(TRIAGE_BUILD_FUZZERS)
  add_executable(fuzz_parsers tests/fuzz/fuzz_parsers.cpp)
  target_link_libraries(fuzz_parsers PRIVATE vt_parsers vt_domain vt_compat vt_build_options)
  target_compile_options(fuzz_parsers PRIVATE -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer -g)
  target_link_options(fuzz_parsers PRIVATE -fsanitize=fuzzer,address,undefined)
endif()

add_custom_target(print_features
  COMMAND triage --version
  DEPENDS triage
  COMMENT "Prints version and active feature set")

include(GNUInstallDirs)
install(TARGETS triage RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DOCDIR})
