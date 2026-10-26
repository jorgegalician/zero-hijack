#include "HttpParser.h"

#include <algorithm>
#include <cctype>

namespace zh::control {

std::string urlDecode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() + 0 && std::isxdigit((unsigned char) s[i + 1]) && std::isxdigit((unsigned char) s[i + 2])) {
            out += char(std::stoi(s.substr(i + 1, 2), nullptr, 16));
            i += 2;
        } else if (s[i] == '+') {
            out += ' ';
        } else {
            out += s[i];
        }
    }
    return out;
}

namespace {
std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}
std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) --b;
    return s.substr(a, b - a);
}
}  // namespace

ParsedRequest parseRequest(const std::string& raw) {
    ParsedRequest out;
    const size_t eol = raw.find("\r\n");
    const std::string line = eol == std::string::npos ? raw : raw.substr(0, eol);
    const size_t s1 = line.find(' '), s2 = s1 == std::string::npos ? std::string::npos : line.find(' ', s1 + 1);
    if (s1 == std::string::npos || s2 == std::string::npos || s1 == 0) return out;

    HttpRequest& r = out.request;
    r.method = line.substr(0, s1);
    const std::string target = line.substr(s1 + 1, s2 - s1 - 1);
    const size_t q = target.find('?');
    r.path = urlDecode(target.substr(0, q));
    if (q != std::string::npos) {
        const std::string qs = target.substr(q + 1);
        size_t pos = 0;
        while (pos <= qs.size()) {
            const size_t amp = qs.find('&', pos);
            const std::string kv = qs.substr(pos, amp == std::string::npos ? std::string::npos : amp - pos);
            const size_t eq = kv.find('=');
            if (!kv.empty()) r.query[urlDecode(kv.substr(0, eq))] = eq == std::string::npos ? "" : urlDecode(kv.substr(eq + 1));
            if (amp == std::string::npos) break;
            pos = amp + 1;
        }
    }
    // Headers: only Host matters.
    size_t pos = eol == std::string::npos ? raw.size() : eol + 2;
    while (pos < raw.size()) {
        const size_t end = raw.find("\r\n", pos);
        const std::string header = raw.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        if (header.empty()) break;
        const size_t colon = header.find(':');
        if (colon != std::string::npos && lower(trim(header.substr(0, colon))) == "host") r.host = lower(trim(header.substr(colon + 1)));
        if (end == std::string::npos) break;
        pos = end + 2;
    }
    out.ok = true;
    return out;
}

bool hostAllowed(const std::string& hostHeader, int port) {
    const std::string h = lower(hostHeader), p = std::to_string(port);
    return h == "127.0.0.1:" + p || h == "localhost:" + p || h == "[::1]:" + p || (port == 80 && (h == "127.0.0.1" || h == "localhost"));
}

}  // namespace zh::control
