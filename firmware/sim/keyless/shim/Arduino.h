#pragma once
// Just enough of Arduino for src/keyless_web.cpp to compile on a computer: see
// page_server.cpp.
#include <cstdint>
#include <cstdlib>
#include <string>

class String {
public:
    String(const char *s = "") : m(s) {}
    String(const std::string &s) : m(s) {}
    const char *c_str() const { return m.c_str(); }
    size_t length() const { return m.size(); }
    bool isEmpty() const { return m.empty(); }
    void reserve(size_t n) { m.reserve(n); }
    void replace(const char *from, const char *to) {
        const std::string f = from, t = to;
        for (size_t at = 0; (at = m.find(f, at)) != std::string::npos; at += t.size()) m.replace(at, f.size(), t);
    }
    String &operator+=(const char *s) { m += s; return *this; }
    bool operator==(const char *s) const { return m == s; }
    bool operator!=(const char *s) const { return m != s; }
    friend String operator+(const char *a, const String &b) { return String(a + b.m); }
    friend String operator+(const String &a, const char *b) { return String(a.m + b); }

private:
    std::string m;
};

uint32_t millis();
void delay(uint32_t ms);
