#include "EventLoop.hpp"
#include "HttpRequest.hpp"
#include "HttpResponse.hpp"
#include "HttpServer.hpp"
#include "Logger.hpp"
#include "SignalSource.hpp"

#include <string>

using namespace mgkl;

int main([[maybe_unused]] int argc, [[maybe_unused]] char const * argv[]) {
    EventLoop loop;

    SignalSource shutdown(&loop, { SIGINT, SIGTERM }, [&loop](int sig) {
        LOG_INFO("received signal %d, shutting down", sig);
        loop.quit();
    });

    HttpServer server(&loop, AnyAddress(8080), "http-demo");
    server.setThreadNum(2);
    server.setKeepAliveTimeout(30.0);

    server.setHttpCallback([](const HttpRequest & request, HttpResponse * response) {
        if (request.method() == "GET" && request.path() == "/") {
            response->setBody("hello from mgkl\n");
        } else if (request.method() == "POST" && request.path() == "/echo") {
            response->setBody(request.body());
        } else {
            response->setStatus(404);
            response->setBody("not found\n");
        }
    });

    server.start();
    LOG_INFO("http demo listening on %s", server.listenAddress().toIpPort().c_str());
    loop.loop();
    return 0;
}
