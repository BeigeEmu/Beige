if(BUILD_TESTING)
    add_executable(intel_386ex_dma_tests
        intel_386ex_dma_test.c
        ../../src/dma.c
        ../../src/chipset/intel_386ex_dma.c
    )
    target_include_directories(intel_386ex_dma_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    beige_test_cpu_shim(intel_386ex_dma_tests)
    add_test(NAME Intel386EX.DMA COMMAND intel_386ex_dma_tests)

    # Beige: the 82810/82810-DC100/82810E GMCH (intel_i810.c, included by
    # the test) with fakes for the memory map, SMRAM, PCI and graphics.
    add_executable(intel_i810_tests intel_i810_test.c)
    target_include_directories(intel_i810_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Intel810.GMCH COMMAND intel_i810_tests)

    # Beige: the ICH/ICH0 variants of intel_ich2.c (included by the test),
    # what it calls outside stubbed.
    add_executable(intel_ich_tests intel_ich_test.c intel_ich_test_stubs.c)
    target_include_directories(intel_ich_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Intel810.ICH COMMAND intel_ich_tests)

    # Beige: the ITE IT8888F PCI-to-ISA bridge (included by the test).
    add_executable(ite_it8888_tests ite_it8888_test.c)
    target_include_directories(ite_it8888_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME ITE.IT8888 COMMAND ite_it8888_tests)

    # Beige: port CF9h of pci.c (included by the test), on the usual chipsets
    # and on the SiS 5581/5597.
    add_executable(pci_reset_tests pci_reset_test.c)
    target_include_directories(pci_reset_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME PCI.ResetControl COMMAND pci_reset_tests)

    add_executable(pc9821_cache_tests
        pc9821_cache_test.c
        ../../src/chipset/pc9821_cache.c
    )
    target_include_directories(pc9821_cache_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_SOURCE_DIR}/src/cpu
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME PC98.AnCacheTest COMMAND pc9821_cache_tests)
endif()
