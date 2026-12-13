cmake_minimum_required(VERSION 3.24)
project(StarveJITReporter LANGUAGES C CXX)
if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "Use the Windows x64 MSVC toolchain")
endif()

# No crash handler in the game or the monitor. Klei retains ownership of SEH.
include(FetchContent)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(SENTRY_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(SENTRY_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(SENTRY_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SENTRY_BACKEND none CACHE STRING "" FORCE)
set(SENTRY_TRANSPORT winhttp CACHE STRING "" FORCE)
FetchContent_Declare(sentry
  URL https://github.com/getsentry/sentry-native/releases/download/0.17.8/sentry-native.zip
  URL_HASH SHA256=3040e052b657edbb69401b00b21b31d381d7fbfce33576bd22f3e32f58d89401)
FetchContent_MakeAvailable(sentry)

file(STRINGS "../../workshop/modinfo.lua" sj_version REGEX "^version = ")
string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" sj_version "${sj_version}")
if(NOT sj_version)
  message(FATAL_ERROR "No release version in modinfo.lua")
endif()
add_executable(StarveJITReporter monitor.cpp report.cpp log.cpp)
target_link_libraries(StarveJITReporter PRIVATE sentry::sentry ole32)
target_compile_features(StarveJITReporter PRIVATE cxx_std_17)
target_compile_definitions(StarveJITReporter PRIVATE UNICODE _UNICODE NOMINMAX
    WIN32_LEAN_AND_MEAN SJ_RELEASE="${sj_version}" _CRT_SECURE_NO_WARNINGS)
target_compile_options(StarveJITReporter PRIVATE /utf-8 /W4 /EHsc)

option(SJ_REPORTER_TESTS "Build isolated crash tests (never install this build)" OFF)
if(SJ_REPORTER_TESTS)
  target_compile_definitions(StarveJITReporter PRIVATE SJ_TEST_FIXTURES)
  add_executable(SJReportFixture ../../tests/reporter/fixture.cpp)
  target_link_libraries(SJReportFixture PRIVATE dbghelp)
  target_compile_features(SJReportFixture PRIVATE cxx_std_17)
else()
  install(TARGETS StarveJITReporter RUNTIME DESTINATION StarveJIT)
  install(FILES "${sentry_SOURCE_DIR}/LICENSE" DESTINATION StarveJIT RENAME LICENSE-sentry.txt)
  file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/reporter.version" "${sj_version}\n")
  install(FILES "${CMAKE_CURRENT_BINARY_DIR}/reporter.version" DESTINATION StarveJIT)
endif()

