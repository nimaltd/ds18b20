# Unity is vendored in test/unity. It is third party code, so it is built as its
# own target and is deliberately left out of this project's -Werror.
add_library(unity STATIC unity/unity.c)
target_include_directories(unity PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/unity)

# ds18b20 has no settings, so one build covers it all. fake/ has an ow and an osal
# that the tests control: the sensors, the bus and the mutex are theirs. The real
# two have their own tests.
add_executable(test_ds18b20 test_ds18b20.c)
target_link_libraries(test_ds18b20 PRIVATE ds18b20 unity)
target_include_directories(test_ds18b20 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/stub)

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    set(DS18B20_WARNINGS -Wall -Wextra -Wpedantic -Werror -Wundef)
    target_compile_options(ds18b20 PRIVATE ${DS18B20_WARNINGS})
    target_compile_options(test_ds18b20 PRIVATE ${DS18B20_WARNINGS})
endif()

add_test(NAME ds18b20 COMMAND test_ds18b20)
