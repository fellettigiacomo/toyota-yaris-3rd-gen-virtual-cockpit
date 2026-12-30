#pragma once
// The part of Arduino's WebServer that src/keyless_web.cpp uses, over the
// requests page_server.cpp hands it.
#include "Arduino.h"
#include <functional>
#include <map>
#include <string>

enum HTTPMethod { HTTP_GET, HTTP_POST };
constexpr size_t CONTENT_LENGTH_UNKNOWN = static_cast<size_t>(-1);

class WebServer {
public:
    using Handler = std::function<void()>;
    void on(const char *path, HTTPMethod method, Handler handler) { m_handlers[{path, method}] = handler; }
    void collectHeaders(const char **, size_t) {}

    bool hasHeader(const char *name) const { return m_requestHeaders.count(name) != 0; }
    bool hasArg(const char *name) const { return m_args.count(name) != 0; }
    String arg(const char *name) const { return m_args.count(name) ? String(m_args.at(name)) : String(); }
    void setContentLength(size_t) {}
    void sendHeader(const char *name, const char *value) { m_headers += std::string(name) + ": " + value + "\r\n"; }
    void send(int code, const char *type, const char *body) { send(code, type, String(body)); }
    void send(int code, const char *type, const String &body) {
        m_code = code;
        m_headers += std::string("Content-Type: ") + type + "\r\n";
        m_body = body.c_str();
    }
    void sendContent(const String &more) { m_body += more.c_str(); }
    void sendContent(const char *more) { m_body += more; }
    struct Client {
        int connected() const { return 1; }
    };
    Client client() const { return {}; }

    // False: no such page.
    bool handle(const std::string &path, HTTPMethod method, const std::map<std::string, std::string> &args,
                const std::map<std::string, std::string> &headers, std::string &response) {
        const auto it = m_handlers.find({path, method});
        if (it == m_handlers.end()) return false;
        m_args = args;
        m_requestHeaders = headers;
        m_headers.clear();
        m_body.clear();
        it->second();
        response = "HTTP/1.1 " + std::to_string(m_code) + " x\r\n" + m_headers +
                   "Content-Length: " + std::to_string(m_body.size()) + "\r\nConnection: close\r\n\r\n" + m_body;
        return true;
    }

private:
    std::map<std::pair<std::string, HTTPMethod>, Handler> m_handlers;
    std::map<std::string, std::string> m_args, m_requestHeaders;
    std::string m_headers, m_body;
    int m_code = 0;
};
