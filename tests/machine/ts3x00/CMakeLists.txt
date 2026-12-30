add_executable(ts3x00_diskonchip_tests ../ts3x00_diskonchip_test.c)
target_compile_definitions(ts3x00_diskonchip_tests PRIVATE _FILE_OFFSET_BITS=64 _LARGEFILE64_SOURCE=1)
target_include_directories(ts3x00_diskonchip_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/src/include
    ${PROJECT_SOURCE_DIR}/src/cpu
    ${PROJECT_BINARY_DIR}/src/include
)
beige_test_cpu_shim(ts3x00_diskonchip_tests)
target_link_libraries(ts3x00_diskonchip_tests PRIVATE minivhd)
add_test(NAME ts3x00_diskonchip COMMAND ts3x00_diskonchip_tests)
