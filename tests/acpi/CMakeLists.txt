# Beige: the ACPI power management blocks (src/acpi.c, included by the
# test) with the real timers and fakes for the rest of the machine.
if(BUILD_TESTING)
    add_executable(acpi_tests acpi_test.c ../../src/timer.c)
    target_include_directories(acpi_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME acpi COMMAND acpi_tests)
endif()
