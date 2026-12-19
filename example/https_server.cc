#include "mgkl/tls/https_server.h"

#include <memory>
#include <string>

#include "mgkl/http/http_request.h"
#include "mgkl/http/http_response.h"
#include "mgkl/log/logger.h"
#include "mgkl/reactor/event_loop.h"
#include "mgkl/reactor/signal_source.h"
#include "mgkl/tls/tls_context.h"

using mgkl::AnyAddress;
using mgkl::EventLoop;
using mgkl::HttpRequest;
using mgkl::HttpResponse;
using mgkl::HttpsServer;
using mgkl::SignalSource;
using mgkl::TlsContext;

int main([[maybe_unused]] int argc, [[maybe_unused]] char const* argv[]) {
  EventLoop loop;

  SignalSource shutdown(&loop, {SIGINT, SIGTERM}, [&loop](int sig) {
    LOG_INFO("received signal %d, shutting down", sig);
    loop.Quit();
  });

  auto context = std::make_shared<TlsContext>();

  if (!context->GenerateSelfSigned("localhost")) {
    LOG_FATAL("failed to generate self-signed certificate");
  }

  HttpsServer server(&loop, AnyAddress(8443), "https-demo", context);
  server.SetThreadNum(2);
  server.SetKeepAliveTimeout(30.0);

  server.SetHttpCallback(
      [](const HttpRequest& request, HttpResponse* response) {
        if (request.Method() == "GET" && request.Path() == "/") {
          response->SetBody("hello over TLS\n");
        } else if (request.Method() == "POST" && request.Path() == "/echo") {
          response->SetBody(request.Body());
        } else {
          response->SetStatus(404);
          response->SetBody("not found\n");
        }
      });

  server.Start();
  LOG_INFO("https demo listening on %s (self-signed)",
           server.ListenAddress().ToIpPort().c_str());
  loop.Loop();
  return 0;
}
