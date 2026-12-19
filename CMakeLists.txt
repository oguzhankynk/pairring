cmake_minimum_required(VERSION 3.25)

project(pairring
  VERSION 0.3.0
  DESCRIPTION "Point-to-point message channel over remotely writable memory"
  LANGUAGES CXX)

# PREPEND: when this project is a subproject (FetchContent, add_subdirectory),
# its own modules must win over same-named modules of the parent project.
list(PREPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

# Only as the top-level project: a subproject must not set its parent's build type.
if(PROJECT_IS_TOP_LEVEL AND NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE "Debug" CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------
find_package(Doxygen QUIET)

option(BUILD_SHARED_LIBS "Build pairring as a shared library" OFF)
# The POSIX shared memory backend: on by default only when pairring is the
# top-level project. A parent project that needs it sets it before adding pairring.
if(PROJECT_IS_TOP_LEVEL AND UNIX)
  set(_pairring_posix_shm_default ON)
else()
  set(_pairring_posix_shm_default OFF)
endif()
option(PAIRRING_WITH_POSIX_SHM "Build the pairring::posix_shm component" ${_pairring_posix_shm_default})
option(PAIRRING_BUILD_TESTS "Build unit tests" ${PROJECT_IS_TOP_LEVEL})
option(PAIRRING_BUILD_EXAMPLES "Build example programs" ${PROJECT_IS_TOP_LEVEL})
# Docs only for the top-level project: as a subproject, its "docs" targets
# would clash with the parent's.
if(PROJECT_IS_TOP_LEVEL AND DOXYGEN_FOUND)
  set(_pairring_docs_default ON)
else()
  set(_pairring_docs_default OFF)
endif()
option(PAIRRING_BUILD_DOCS "Build the Doxygen API reference ('docs' / 'docs-check' targets)" ${_pairring_docs_default})
option(PAIRRING_ENABLE_CLANG_TIDY "Run clang-tidy on the pairring target while building" OFF)
option(PAIRRING_ENABLE_CPPCHECK "Run cppcheck on the pairring target while building" OFF)
option(PAIRRING_ENABLE_COVERAGE "Build pairring and its tests with --coverage instrumentation" OFF)
option(PAIRRING_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
set(PAIRRING_SANITIZER "" CACHE STRING
  "Semicolon-separated sanitizers to enable, e.g. 'address;undefined' or 'thread'")

include(CompilerWarnings)
include(Sanitizers)
include(Coverage)
include(ClangTidy)
include(Cppcheck)
include(Doxygen)
include(Dependencies)

include(GNUInstallDirs)  # src/ installs the generated header
add_subdirectory(src)
if(PAIRRING_WITH_POSIX_SHM)
  add_subdirectory(posix_shm)
endif()

if(PAIRRING_BUILD_TESTS)
  enable_testing()
  pairring_fetch_test_dependencies()
  add_subdirectory(tests)
endif()

if(PAIRRING_BUILD_EXAMPLES)
  add_subdirectory(examples)
endif()

if(PAIRRING_BUILD_DOCS)
  pairring_add_doxygen_targets()
endif()

# ---------------------------------------------------------------------------
# Install / export
# ---------------------------------------------------------------------------
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

# One export set per component: the package config loads a component's
# targets only when it was built and installed.
install(TARGETS pairring_core
  EXPORT pairringCoreTargets
  LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
  ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
  INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

install(DIRECTORY include/pairring DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

install(EXPORT pairringCoreTargets
  FILE pairringCoreTargets.cmake
  NAMESPACE pairring::
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/pairring)

if(PAIRRING_WITH_POSIX_SHM)
  install(TARGETS pairring_posix_shm EXPORT pairringPosixShmTargets)
  install(EXPORT pairringPosixShmTargets
    FILE pairringPosixShmTargets.cmake
    NAMESPACE pairring::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/pairring)
endif()

configure_package_config_file(
  "${CMAKE_CURRENT_SOURCE_DIR}/cmake/pairringConfig.cmake.in"
  "${CMAKE_CURRENT_BINARY_DIR}/pairringConfig.cmake"
  INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/pairring)

write_basic_package_version_file(
  "${CMAKE_CURRENT_BINARY_DIR}/pairringConfigVersion.cmake"
  VERSION ${PROJECT_VERSION}
  COMPATIBILITY SameMinorVersion)

install(FILES
  "${CMAKE_CURRENT_BINARY_DIR}/pairringConfig.cmake"
  "${CMAKE_CURRENT_BINARY_DIR}/pairringConfigVersion.cmake"
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/pairring)
