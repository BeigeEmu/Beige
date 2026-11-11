# Beige: the COM port modems' AT engine, identification and line, against
# stubbed sockets, clock and speaker; and the voice codecs.  Beige ISP (its
# calls, telephone exchange and voice calls) is a separate project with its
# own tests: BeigeEmu/Beige-ISP.  No test framework; non-zero on failure.
if(BUILD_TESTING)
    add_executable(modem_tests
        modem_test.c
        ../../src/char/char_modem.c
        ../../src/char/modem_voice.c
    )
    target_include_directories(modem_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(WIN32)
        target_link_libraries(modem_tests PRIVATE ws2_32)
    endif()
    add_test(NAME Modem.char_modem COMMAND modem_tests)

    # The voice codecs: Rockwell ADPCM, mu-law/A-law, the rate converter.
    add_executable(voice_tests
        voice_codec_test.c
        ../../src/char/modem_voice.c
    )
    target_include_directories(voice_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/include
        ${PROJECT_BINARY_DIR}/src/include
    )
    if(NOT WIN32)
        target_link_libraries(voice_tests PRIVATE m)
    endif()
    add_test(NAME Modem.voice COMMAND voice_tests)
endif()
