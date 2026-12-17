find_package(OpenSSL REQUIRED)

add_library(mgkl_tls SHARED tls_context.cc https_server.cc tls_session.cc)
target_include_directories(mgkl_tls PUBLIC ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(mgkl_tls PUBLIC mgkl::core OpenSSL::SSL OpenSSL::Crypto)

add_library(mgkl::tls ALIAS mgkl_tls)
