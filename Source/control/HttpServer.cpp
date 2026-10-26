#include "HttpServer.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cctype>
#include <cerrno>
#include <cstring>

namespace zh::control {

namespace {

const char* reason(int status) {
    switch (status) {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    default: return "Error";
    }
}

}  // namespace

HttpServer::~HttpServer() { stop(); }

Error HttpServer::start(int port, Handler handler) {
    stop();
    handler_ = std::move(handler);
    port_ = port;
    listenFd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listenFd_ < 0) return Error{Err::SocketCreate};
    int yes = 1;
    setsockopt(listenFd_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(uint16_t(port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);   // never reachable from the network
    if (::bind(listenFd_, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0 || ::listen(listenFd_, 16) != 0) {
        Error err{Err::PortOpen, "127.0.0.1:" + std::to_string(port) + ", " + std::strerror(errno)};
        ::close(listenFd_);
        listenFd_ = -1;
        return err;
    }
    running_ = true;
    thread_ = std::thread([this] { loop(); });
    return {};
}

void HttpServer::stop() {
    if (!running_.exchange(false)) return;
    if (thread_.joinable()) thread_.join();
    if (listenFd_ >= 0) ::close(listenFd_);
    listenFd_ = -1;
}

void HttpServer::loop() {
    while (running_) {
        pollfd p{listenFd_, POLLIN, 0};
        if (::poll(&p, 1, 200) <= 0) continue;
        int fd = ::accept(listenFd_, nullptr, nullptr);
        if (fd < 0) continue;
        serve(fd);
        ::close(fd);
    }
}

void HttpServer::serve(int fd) {
    timeval tv{2, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    std::string req;
    char buf[2048];
    while (req.find("\r\n\r\n") == std::string::npos && req.size() < 16384) {
        ssize_t n = ::recv(fd, buf, sizeof buf, 0);
        if (n <= 0) break;
        req.append(buf, size_t(n));
    }
    HttpResponse res;
    const ParsedRequest parsed = parseRequest(req);
    if (!parsed.ok) {
        res.status = 400;
        res.body = "{\"error\":\"bad request\"}";
    } else if (!hostAllowed(parsed.request.host, port_)) {
        res.status = 403;
        res.body = "{\"error\":\"host\"}";
    } else {
        res = handler_(parsed.request);
    }
    std::string out = "HTTP/1.1 " + std::to_string(res.status) + " " + reason(res.status) + "\r\nContent-Type: " + res.contentType +
                      "; charset=utf-8\r\nContent-Length: " + std::to_string(res.body.size()) +
                      "\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n" + res.body;
    size_t sent = 0;
    while (sent < out.size()) {
        ssize_t n = ::send(fd, out.data() + sent, out.size() - sent, 0);
        if (n <= 0) break;
        sent += size_t(n);
    }
}

}  // namespace zh::control
