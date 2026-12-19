set(MGKL_CORE_SOURCES
    base/any_address.cc
    base/buffer.cc
    base/current_thread.cc
    base/socket.cc
    base/thread.cc
    base/timestamp.cc
    reactor/channel.cc
    reactor/default_poller.cc
    reactor/epoll_poller.cc
    reactor/event_loop.cc
    reactor/event_loop_thread.cc
    reactor/event_loop_thread_pool.cc
    reactor/poller.cc
    reactor/signal_source.cc
    reactor/time_wheel.cc
    reactor/wall_clock.cc
    net/acceptor.cc
    net/arq_session.cc
    net/connector.cc
    net/dgram_endpoint.cc
    net/tcp_client.cc
    net/tcp_connection.cc
    net/tcp_server.cc
    codec/length_prefixed_codec.cc
    http/http_codec.cc
    http/http_request.cc
    http/http_request_parser.cc
    http/http_response.cc
    http/http_server.cc
    log/async_logging.cc
    log/log_file.cc
    log/logger.cc
)

add_library(mgkl_core SHARED ${MGKL_CORE_SOURCES})

target_include_directories(mgkl_core PUBLIC ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(mgkl_core PUBLIC Threads::Threads)

add_library(mgkl::core ALIAS mgkl_core)
