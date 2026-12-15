add_executable(mgkl_echo_bench echo_bench.cpp)
target_link_libraries(mgkl_echo_bench PRIVATE mgkl::core)

add_executable(mgkl_fileserver fileserver_fixture.cpp)
target_link_libraries(mgkl_fileserver PRIVATE mgkl::core)

# 官方 KCP 仅作为基线；第三方代码抑制告警
add_library(mgkl_kcp STATIC kcp/ikcp.c)
target_include_directories(mgkl_kcp PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/kcp)
target_compile_options(mgkl_kcp PRIVATE -w)

add_executable(mgkl_udp_bench udp_arq_bench.cpp)
target_link_libraries(mgkl_udp_bench PRIVATE mgkl::core mgkl_kcp)

# 小规模持续丢包烟雾测试：防止 ARQ 窗口/快速重传回归
add_test(NAME mgkl_udp_bench_smoke
         COMMAND mgkl_udp_bench --stack both --mode bulk --bytes 262144 --chunk 4096 --drop 50 --timeout 10)
set_tests_properties(mgkl_udp_bench_smoke PROPERTIES TIMEOUT 30)
