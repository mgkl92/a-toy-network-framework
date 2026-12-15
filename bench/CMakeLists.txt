add_executable(mgkl_echo_bench echo_bench.cpp)
target_link_libraries(mgkl_echo_bench PRIVATE mgkl::core)

add_executable(mgkl_fileserver fileserver_fixture.cpp)
target_link_libraries(mgkl_fileserver PRIVATE mgkl::core)
