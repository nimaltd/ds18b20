cmake_minimum_required(VERSION 3.16)

# For a CMake project that does not use libnima. In your CMakeLists.txt:
#
#   add_subdirectory(ow)
#   add_subdirectory(osal)
#   add_subdirectory(ds18b20)
#   target_link_libraries(${CMAKE_PROJECT_NAME} nimaltd::ds18b20)
#
# INTERFACE on purpose, the same kind of target libnima writes: ds18b20.c is
# compiled as part of your own target, so it finds main.h and the HAL with your
# include paths and defines. The host tests are a project of their own, in test/.

add_library(ds18b20_lib INTERFACE)
add_library(nimaltd::ds18b20 ALIAS ds18b20_lib)

target_sources(ds18b20_lib INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src/ds18b20.c)
target_include_directories(ds18b20_lib INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_features(ds18b20_lib INTERFACE c_std_11)

# ds18b20 talks to the bus through ow, and waits and locks through osal. Add them
# to the build as well, with add_subdirectory(ow) and add_subdirectory(osal),
# before or after this one.
target_link_libraries(ds18b20_lib INTERFACE nimaltd::ow nimaltd::osal)
