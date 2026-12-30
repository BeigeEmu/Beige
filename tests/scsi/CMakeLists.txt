if(BUILD_TESTING)
    add_subdirectory(pc98)
    add_subdirectory(sc98)
    add_subdirectory(tape)
    add_subdirectory(wd33c93b)
    add_executable(aic6360_tests aic6360_test.cpp ../../src/scsi/scsi_aic6360.c)
    target_include_directories(aic6360_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_link_libraries(aic6360_tests PRIVATE GTest::gtest_main)
    include(GoogleTest)
    gtest_discover_tests(aic6360_tests)
endif()

if(BUILD_TESTING)
    # Two cards of one kind have PCI registers of their own. Optimised as a whole
    # program, which drops the rest of each card and what that refers to.
    foreach(card buslogic pcscsi ncr53c8xx)
        add_executable(scsi_pci_regs_${card}_tests scsi_pci_regs_${card}.c)
        target_include_directories(scsi_pci_regs_${card}_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_SOURCE_DIR}/src/cpu
            ${PROJECT_BINARY_DIR}/src/include
        )
        target_compile_options(scsi_pci_regs_${card}_tests PRIVATE -ffunction-sections -fdata-sections)
        target_link_options(scsi_pci_regs_${card}_tests PRIVATE
            $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
            $<$<NOT:$<PLATFORM_ID:Darwin>>:-Wl,--gc-sections>
        )
        set_property(TARGET scsi_pci_regs_${card}_tests PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
        add_test(NAME Scsi.PciRegs.${card} COMMAND scsi_pci_regs_${card}_tests)
    endforeach()

    # The DC-390's EEPROM, read through the PCI registers, with the card's BIOS on and off.
    add_executable(scsi_dc390_eeprom_tests scsi_dc390_eeprom.c)
    target_include_directories(scsi_dc390_eeprom_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    target_compile_options(scsi_dc390_eeprom_tests PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(scsi_dc390_eeprom_tests PRIVATE
        $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
        $<$<NOT:$<PLATFORM_ID:Darwin>>:-Wl,--gc-sections>
    )
    set_property(TARGET scsi_dc390_eeprom_tests PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
    add_test(NAME Scsi.Dc390Eeprom COMMAND scsi_dc390_eeprom_tests)
endif()
