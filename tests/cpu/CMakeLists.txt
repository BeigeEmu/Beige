if(BUILD_TESTING)
    add_executable(x87_f2xm1_tests x87_f2xm1_test.cpp)
    target_include_directories(x87_f2xm1_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/cpu)
    target_link_libraries(x87_f2xm1_tests PRIVATE softfloat3e)
    add_test(NAME x87_f2xm1_tests COMMAND x87_f2xm1_tests)

    add_executable(cpu_interrupt_tests
        x86_interrupt_test.cpp
        ../../src/pic.c
    )
    add_executable(codegen_reuse_tests codegen_reuse_test.cpp)
    if(DYNAREC)
        add_executable(codegen_shift_cl_tests
            codegen_shift_cl_test.cpp
            ../../src/codegen/codegen_ops_shift.c
        )
        target_include_directories(codegen_shift_cl_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/codegen
        )
        target_compile_definitions(codegen_shift_cl_tests PRIVATE USE_DYNAREC)
        # Beige: where codegen_ir_compile() sends the jumps inside a block.
        add_executable(codegen_ir_jump_tests
            codegen_ir_jump_test.cpp
            codegen_ir_jump_stubs.c
            ../../src/codegen/codegen_ir.c
        )
        target_include_directories(codegen_ir_jump_tests PRIVATE
            ${PROJECT_SOURCE_DIR}/src/codegen
        )
        target_compile_definitions(codegen_ir_jump_tests PRIVATE USE_DYNAREC)
    endif()
    if(DYNAREC)
        # Beige: the x86-64 store routines, run on the host.
        add_executable(codegen_x86_64_store_tests
            codegen_x86_64_store_test.c
            ../../src/codegen/codegen_backend_x86-64_ops.c
            ../../src/codegen/codegen_backend_x86-64_ops_sse.c
        )
        target_include_directories(codegen_x86_64_store_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/codegen)
        target_compile_definitions(codegen_x86_64_store_tests PRIVATE USE_DYNAREC)
        target_compile_options(codegen_x86_64_store_tests PRIVATE
            $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections;-Wno-unused-function>
        )
        target_link_options(codegen_x86_64_store_tests PRIVATE
            $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
            $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<C_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
        )
        beige_test_cpu_shim(codegen_x86_64_store_tests)
        set_target_properties(codegen_x86_64_store_tests PROPERTIES INTERPROCEDURAL_OPTIMIZATION TRUE)
        add_test(NAME Codegen.X86_64.Store COMMAND codegen_x86_64_store_tests)
    endif()
    add_executable(x87_fistp_tests x87_fistp_test.cpp ../../src/cpu/x87_ferr.c)
    add_executable(x87_fistp_new_tags_tests x87_fistp_test.cpp ../../src/cpu/x87_ferr.c)
    # Beige: the TR6/TR7 TLB test registers alone.
    add_executable(cpu_tr_tlb_tests cpu_tr_tlb_test.cpp ../../src/cpu/cpu_tr_tlb.c)
    set(cpu_test_targets cpu_interrupt_tests codegen_reuse_tests x87_fistp_tests x87_fistp_new_tags_tests cpu_tr_tlb_tests)
    if(TARGET codegen_shift_cl_tests)
        list(APPEND cpu_test_targets codegen_shift_cl_tests codegen_ir_jump_tests)
    endif()
    beige_test_cpu_shim(cpu_interrupt_tests)
    if(TARGET codegen_shift_cl_tests)
        beige_test_cpu_shim(codegen_shift_cl_tests)
        beige_test_cpu_shim(codegen_ir_jump_tests)
    endif()
    # The emulator sources these link (pic.c, the codegen ops) call much the
    # tests never reach: link-time optimisation drops it (MinGW's ld still wants every
    # symbol of a section --gc-sections would remove).
    set_target_properties(cpu_interrupt_tests x87_fistp_tests x87_fistp_new_tags_tests
        PROPERTIES INTERPROCEDURAL_OPTIMIZATION TRUE
    )
    if(TARGET codegen_shift_cl_tests)
        set_target_properties(codegen_shift_cl_tests PROPERTIES INTERPROCEDURAL_OPTIMIZATION TRUE)
        set_target_properties(codegen_ir_jump_tests PROPERTIES INTERPROCEDURAL_OPTIMIZATION TRUE)
    endif()
    foreach(target ${cpu_test_targets})
        target_include_directories(${target} PRIVATE
            ${PROJECT_SOURCE_DIR}/src/include
            ${PROJECT_SOURCE_DIR}/src/cpu
            ${PROJECT_BINARY_DIR}/src/include
        )
        target_compile_options(${target} PRIVATE
            $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-ffunction-sections;-fdata-sections>
        )
        target_link_options(${target} PRIVATE
            $<$<PLATFORM_ID:Darwin>:-Wl,-dead_strip>
            $<$<AND:$<NOT:$<PLATFORM_ID:Darwin>>,$<CXX_COMPILER_ID:GNU,Clang>>:-Wl,--gc-sections>
        )
        target_link_libraries(${target} PRIVATE GTest::gtest_main)
        include(GoogleTest)
        if(target MATCHES "^x87_fistp")
            target_compile_options(${target} PRIVATE
                $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wno-unused-function>
            )
            gtest_discover_tests(${target} TEST_PREFIX "${target}.")
        else()
            gtest_discover_tests(${target})
        endif()
    endforeach()
endif()
