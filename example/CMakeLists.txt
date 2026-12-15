add_executable(testserver testserver.cpp)
target_link_libraries(testserver PRIVATE mgkl::core)

add_executable(httpserver httpserver.cpp)
target_link_libraries(httpserver PRIVATE mgkl::core)

add_executable(httpsserver httpsserver.cpp)
target_link_libraries(httpsserver PRIVATE mgkl::tls)
