# pairring::posix_shm: regions in POSIX shared memory, for two processes on one
# host. Optional. Its header lives in its own include directory, so in a build
# tree code that links only pairring::core cannot include it.
add_library(pairring_posix_shm INTERFACE)
add_library(pairring::posix_shm ALIAS pairring_posix_shm)
set_target_properties(pairring_posix_shm PROPERTIES EXPORT_NAME posix_shm)

target_include_directories(pairring_posix_shm
  INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
# rt: shm_open lives there before glibc 2.34 (a stub after).
target_link_libraries(pairring_posix_shm INTERFACE pairring_core $<$<PLATFORM_ID:Linux>:rt>)

install(FILES include/pairring/posix_shm.hpp DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/pairring)

# Compiles the header on its own, like src/header_check.cpp does for the core.
add_library(pairring_posix_shm_header_check OBJECT header_check.cpp)
target_link_libraries(pairring_posix_shm_header_check PRIVATE pairring_posix_shm)

pairring_set_warnings(pairring_posix_shm_header_check)
pairring_enable_sanitizers(pairring_posix_shm_header_check)
pairring_enable_clang_tidy(pairring_posix_shm_header_check)
pairring_enable_cppcheck(pairring_posix_shm_header_check)
