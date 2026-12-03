cmake_minimum_required(VERSION 3.18)
project(deepep_urma_connect LANGUAGES CXX)

set(CANN_ROOT "/usr/local/Ascend/cann-9.3.0" CACHE PATH "CANN toolkit")
set(SHMEM_INCLUDE_DIR "" CACHE PATH "Pinned SHMEM public include directory")
set(SHMEM_LIBRARY "" CACHE FILEPATH "Pinned libshmem.so")
if(NOT EXISTS "${SHMEM_INCLUDE_DIR}/host/init/shmem_host_init.h" OR NOT EXISTS "${SHMEM_LIBRARY}")
    message(FATAL_ERROR "Set SHMEM_INCLUDE_DIR and SHMEM_LIBRARY from the same pinned SDK")
endif()
find_library(ASCENDCL_LIBRARY ascendcl PATHS "${CANN_ROOT}/lib64" NO_DEFAULT_PATH REQUIRED)
get_filename_component(SHMEM_LIBRARY_DIR "${SHMEM_LIBRARY}" DIRECTORY)

# Host executable only: no Ascend C compiler, operator, or device object.
add_executable(urma_connect_probe main.cpp)
target_compile_features(urma_connect_probe PRIVATE cxx_std_17)
target_compile_options(urma_connect_probe PRIVATE -Wall -Wextra -Werror)
target_include_directories(urma_connect_probe PRIVATE "${CANN_ROOT}/include" "${SHMEM_INCLUDE_DIR}")
target_link_libraries(urma_connect_probe PRIVATE "${SHMEM_LIBRARY}" "${ASCENDCL_LIBRARY}" ${CMAKE_DL_LIBS})
set_target_properties(urma_connect_probe PROPERTIES BUILD_RPATH "${SHMEM_LIBRARY_DIR};${CANN_ROOT}/lib64")
