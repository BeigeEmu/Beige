# Beige: the PC Card controller against fake cards, I/O space, memory map,
# PIC and timer; and the emulated cards' CIS.  No test framework; each test
# returns non-zero on failure.
if(BUILD_TESTING)
    add_executable(pcmcia_pcic_tests
        pcic_test.c
        ../../src/pcmcia/pcic_pd6722.c
    )
    target_include_directories(pcmcia_pcic_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Pcmcia.pcic COMMAND pcmcia_pcic_tests)

    # The Intel 82092AA: its PCI function on the same socket core.
    add_executable(pcmcia_i82092_tests
        i82092_test.c
        ../../src/pcmcia/pcic_pd6722.c
        ../../src/pcmcia/pcic_i82092aa.c
    )
    target_include_directories(pcmcia_i82092_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Pcmcia.i82092 COMMAND pcmcia_i82092_tests)

    # The CL-PD6729: its PCI side, extended registers and interrupt wiring.
    add_executable(pcmcia_pd6729_tests
        pd6729_test.c
        ../../src/pcmcia/pcic_pd6722.c
        ../../src/pcmcia/pcic_pd6729.c
    )
    target_include_directories(pcmcia_pd6729_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Pcmcia.pd6729 COMMAND pcmcia_pd6729_tests)

    # The Vadem VG-469: its unlock, voltage select and status changes.
    add_executable(pcmcia_vg469_tests
        vg469_test.c
        ../../src/pcmcia/pcic_pd6722.c
        ../../src/pcmcia/pcic_vg469.c
    )
    target_include_directories(pcmcia_vg469_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Pcmcia.vg469 COMMAND pcmcia_vg469_tests)

    # The cards' CIS: parsed by Linux cistpl.c's rules, Windows 9x IDs.
    add_executable(pcmcia_cis_tests
        cis_test.c
        ../../src/pcmcia/pccard_cis.c
    )
    target_include_directories(pcmcia_cis_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Pcmcia.cis COMMAND pcmcia_cis_tests)

    # Multi-function cards: the MFC CIS walked by cistpl.c's rules, the
    # functions' configuration registers, I/O routing and the shared IREQ.
    add_executable(pcmcia_mfc_tests
        mfc_test.c
        ../../src/pcmcia/pccard_mfc.c
        ../../src/pcmcia/pccard_cis.c
    )
    target_include_directories(pcmcia_mfc_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Pcmcia.mfc COMMAND pcmcia_mfc_tests)

    # The slots' hot plugging: cards put in, taken out, swapped, and put in
    # again with new settings (the PCMCIA settings' soft changes).
    add_executable(pcmcia_slots_tests
        slots_test.c
        ../../src/pcmcia/pcmcia.c
    )
    target_include_directories(pcmcia_slots_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    add_test(NAME Pcmcia.slots COMMAND pcmcia_slots_tests)
endif()
