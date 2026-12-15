# The example runs over POSIX shared memory, so it needs that component.
if(NOT TARGET pairring::posix_shm)
  message(STATUS "pairring: examples skipped (PAIRRING_WITH_POSIX_SHM is OFF)")
  return()
endif()

add_executable(pairring_shm_pingpong shm_pingpong.cpp)
target_link_libraries(pairring_shm_pingpong PRIVATE pairring::posix_shm)
pairring_set_warnings(pairring_shm_pingpong)
pairring_enable_sanitizers(pairring_shm_pingpong)
