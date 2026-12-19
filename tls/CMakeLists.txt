find_package(OpenSSL REQUIRED)

add_library(mgkl_tls SHARED
    src/tls_context.cc
    src/https_server.cc
    src/tls_session.cc
)

target_include_directories(mgkl_tls
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(mgkl_tls PUBLIC mgkl::core OpenSSL::SSL OpenSSL::Crypto)

add_library(mgkl::tls ALIAS mgkl_tls)
