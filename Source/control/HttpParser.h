#pragma once

#include <map>
#include <string>

namespace zh::control {

struct HttpRequest {
    std::string method;
    std::string path;                                 // URL-decoded, without the query
    std::map<std::string, std::string> query;
    std::string host;                                 // the Host header, lower case
};

// Reads the request line and headers of one HTTP/1.x request. `ok` is false when the line is not "METHOD target VERSION".
struct ParsedRequest {
    bool ok = false;
    HttpRequest request;
};
ParsedRequest parseRequest(const std::string& raw);

std::string urlDecode(const std::string& s);

// The control server answers browsers' and Shortcuts' requests to itself only. A page on the web can make a browser send
// a request to 127.0.0.1 (DNS rebinding), but cannot make it send a Host header that names the loopback address, so
// anything else is refused.
bool hostAllowed(const std::string& hostHeader, int port);

}  // namespace zh::control
