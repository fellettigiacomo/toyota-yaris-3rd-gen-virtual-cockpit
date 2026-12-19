#pragma once

// What this build is. Defined in src/generated/build_info.cpp, written by
// scripts/build_meta.py before every PlatformIO build.
namespace BuildInfo {

extern const char kSha[]; // "a1b2c3d" on GitHub Actions, "a1b2c3d-dev" elsewhere
extern const int kRun;    // GitHub Actions run number, 0 elsewhere
extern const bool kCi;    // built by GitHub Actions

} // namespace BuildInfo
