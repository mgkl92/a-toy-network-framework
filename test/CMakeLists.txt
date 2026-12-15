add_executable(mgkl_tests
    main.cpp
    buffer_test.cpp
    timestamp_test.cpp
    address_test.cpp
    timer_test.cpp
    codec_test.cpp
    dgram_test.cpp
    arq_test.cpp
    http_test.cpp
    tls_test.cpp
    asynclog_test.cpp
    signal_test.cpp
    client_test.cpp
    eventloop_test.cpp
)

target_include_directories(mgkl_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(mgkl_tests PRIVATE mgkl::core mgkl::tls)

add_test(NAME unit COMMAND mgkl_tests)
add_test(NAME unit.dryrun COMMAND mgkl_tests --list-test-cases)
