#pragma once

#include <atomic>
#include <functional>
#include <map>
#include <string>
#include <thread>

namespace zh::control {

struct HttpRequest {
    std::string method;
    std::string path;                                 // URL-decoded, without the query
    std::map<std::string, std::string> query;
};

struct HttpResponse {
    int status = 200;
    std::string contentType = "application/json";
    std::string body;
};

// Minimal HTTP/1.1 server bound to 127.0.0.1 only. One short request per connection, which is all the
// Stream Deck "Website" action (GET in the background) needs.
class HttpServer {
public:
    using Handler = std::function<HttpResponse(const HttpRequest&)>;

    ~HttpServer();
    std::string start(int port, Handler handler);   // empty on success
    void stop();
    bool running() const { return running_.load(); }

private:
    void loop();
    void serve(int fd);

    int listenFd_ = -1;
    std::atomic<bool> running_{false};
    std::thread thread_;
    Handler handler_;
};

}  // namespace zh::control
