add_executable(testserver test_server.cc)
target_link_libraries(testserver PRIVATE mgkl::core)

add_executable(httpserver http_server.cc)
target_link_libraries(httpserver PRIVATE mgkl::core)

add_executable(httpsserver https_server.cc)
target_link_libraries(httpsserver PRIVATE mgkl::tls)
