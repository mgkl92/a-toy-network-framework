#include "mgkl/http/http_server.h"

#include <string>

#include "mgkl/http/http_request.h"
#include "mgkl/http/http_response.h"
#include "mgkl/log/logger.h"
#include "mgkl/reactor/event_loop.h"
#include "mgkl/reactor/signal_source.h"

using mgkl::AnyAddress;
using mgkl::EventLoop;
using mgkl::HttpRequest;
using mgkl::HttpResponse;
using mgkl::HttpServer;
using mgkl::SignalSource;

int main([[maybe_unused]] int argc, [[maybe_unused]] char const* argv[]) {
  EventLoop loop;

  SignalSource shutdown(&loop, {SIGINT, SIGTERM}, [&loop](int sig) {
    LOG_INFO("received signal %d, shutting down", sig);
    loop.Quit();
  });

  HttpServer server(&loop, AnyAddress(8080), "http-demo");
  server.SetThreadNum(2);
  server.SetKeepAliveTimeout(30.0);

  server.SetHttpCallback(
      [](const HttpRequest& request, HttpResponse* response) {
        if (request.Method() == "GET" && request.Path() == "/") {
          response->SetBody("hello from mgkl\n");
        } else if (request.Method() == "POST" && request.Path() == "/echo") {
          response->SetBody(request.Body());
        } else {
          response->SetStatus(404);
          response->SetBody("not found\n");
        }
      });

  server.Start();
  LOG_INFO("http demo listening on %s",
           server.ListenAddress().ToIpPort().c_str());
  loop.Loop();
  return 0;
}
