cmake_minimum_required(VERSION 3.16)

# The version is written once, in libnima.yml, so there is none here.
project(ds18b20
    LANGUAGES   C
    DESCRIPTION "DS18B20 temperature sensors, one or many on a 1-Wire bus, on the STM32 HAL"
    HOMEPAGE_URL "https://github.com/nimaltd/ds18b20")

option(DS18B20_BUILD_TESTS "Build the host unit tests" OFF)

# ds18b20.h includes the platform main.h, which it does not ship, for the HAL's
# tick. Point DS18B20_CONFIG_DIR at the folder holding it, normally Core/Inc in a
# CubeMX project. The tests supply a stub instead.
if(DS18B20_BUILD_TESTS AND NOT DEFINED DS18B20_CONFIG_DIR)
    set(DS18B20_CONFIG_DIR "${CMAKE_CURRENT_SOURCE_DIR}/test/stub")
endif()

add_library(ds18b20 STATIC src/ds18b20.c)
add_library(nimaltd::ds18b20 ALIAS ds18b20)

target_include_directories(ds18b20 PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>)

target_compile_features(ds18b20 PUBLIC c_std_11)

if(DEFINED DS18B20_CONFIG_DIR)
    target_include_directories(ds18b20 PUBLIC ${DS18B20_CONFIG_DIR})
endif()

# ds18b20 talks to the bus through ow, and waits and locks through osal. Add both
# to the build as well, with add_subdirectory(osal) and add_subdirectory(ow),
# before or after this one. The tests use fakes instead, which let them make up
# any sensor and any fault.
if(DS18B20_BUILD_TESTS)
    target_include_directories(ds18b20 PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/test/fake)
else()
    target_link_libraries(ds18b20 PUBLIC nimaltd::ow nimaltd::osal)
endif()

if(DS18B20_BUILD_TESTS)
    enable_testing()
    add_subdirectory(test)
endif()
