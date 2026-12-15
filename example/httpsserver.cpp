#include "EventLoop.hpp"
#include "HttpRequest.hpp"
#include "HttpResponse.hpp"
#include "HttpsServer.hpp"
#include "Logger.hpp"
#include "SignalSource.hpp"
#include "TlsContext.hpp"

#include <memory>
#include <string>

using namespace mgkl;

int main([[maybe_unused]] int argc, [[maybe_unused]] char const * argv[]) {
    EventLoop loop;

    SignalSource shutdown(&loop, { SIGINT, SIGTERM }, [&loop](int sig) {
        LOG_INFO("received signal %d, shutting down", sig);
        loop.quit();
    });

    auto context = std::make_shared<TlsContext>();

    if (!context->generateSelfSigned("localhost")) {
        LOG_FATAL("failed to generate self-signed certificate");
    }

    HttpsServer server(&loop, AnyAddress(8443), "https-demo", context);
    server.setThreadNum(2);
    server.setKeepAliveTimeout(30.0);

    server.setHttpCallback([](const HttpRequest & request, HttpResponse * response) {
        if (request.method() == "GET" && request.path() == "/") {
            response->setBody("hello over TLS\n");
        } else if (request.method() == "POST" && request.path() == "/echo") {
            response->setBody(request.body());
        } else {
            response->setStatus(404);
            response->setBody("not found\n");
        }
    });

    server.start();
    LOG_INFO("https demo listening on %s (self-signed)", server.listenAddress().toIpPort().c_str());
    loop.loop();
    return 0;
}
