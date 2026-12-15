find_package(OpenSSL REQUIRED)

add_library(mgkl_tls SHARED TlsContext.cpp HttpsServer.cpp)
target_include_directories(mgkl_tls PUBLIC ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(mgkl_tls PUBLIC mgkl::core OpenSSL::SSL OpenSSL::Crypto)

add_library(mgkl::tls ALIAS mgkl_tls)
