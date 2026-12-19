#pragma once

#include <cstddef>
#include <cstdint>

// The maintenance settings page, web/index.html gzipped. Defined in
// src/generated/web_page.cpp, written by scripts/build_meta.py before every
// PlatformIO build.
namespace WebPage {

extern const uint8_t kGz[];
extern const size_t kGzLen;

} // namespace WebPage
