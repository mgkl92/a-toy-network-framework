add_executable(mgkl_tests
    main.cc
    buffer_test.cc
    timestamp_test.cc
    address_test.cc
    timer_test.cc
    codec_test.cc
    dgram_test.cc
    arq_test.cc
    http_test.cc
    tls_test.cc
    async_log_test.cc
    signal_test.cc
    client_test.cc
    event_loop_test.cc
)

target_include_directories(mgkl_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(mgkl_tests PRIVATE mgkl::core mgkl::tls)

add_test(NAME unit COMMAND mgkl_tests)
add_test(NAME unit.dryrun COMMAND mgkl_tests --list-test-cases)
