// Hardware description: CPU name, threads, RAM, OS and the GL vendor strings.
//
// Only uses APIs that exist on Windows XP and newer (the static Windows build
// pins _WIN32_WINNT=0x0501), Linux and macOS. No GL headers here: the scenes
// hand the glGetString() results to recordGpu() once a context exists.
#pragma once

#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#include <sys/utsname.h>
#include <unistd.h>
#else
#include <sys/utsname.h>
#include <unistd.h>
#endif

namespace hardware {

struct GpuInfo {
  std::string renderer, vendor, version;
  bool known = false;
};

inline GpuInfo &gpu() {
  static GpuInfo g;
  return g;
}

// Keeps the first context's strings (all scenes use the same adapter).
inline void recordGpu(const char *renderer, const char *vendor, const char *version) {
  GpuInfo &g = gpu();
  if (g.known) return;
  g.renderer = renderer ? renderer : "(unknown)";
  g.vendor = vendor ? vendor : "(unknown)";
  g.version = version ? version : "(unknown)";
  g.known = true;
}

inline std::string trim(const std::string &s) {
  const size_t a = s.find_first_not_of(" \t\r\n");
  if (a == std::string::npos) return "";
  const size_t b = s.find_last_not_of(" \t\r\n");
  return s.substr(a, b - a + 1);
}

inline std::string cpuName() {
#if defined(_WIN32)
  HKEY key;
  if (RegOpenKeyExA(HKEY_LOCAL_MACHINE,
                    "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", 0,
                    KEY_READ, &key) == ERROR_SUCCESS) {
    char buf[256];
    DWORD size = sizeof(buf);
    DWORD type = 0;
    const LONG rc = RegQueryValueExA(key, "ProcessorNameString", nullptr, &type,
                                     reinterpret_cast<LPBYTE>(buf), &size);
    RegCloseKey(key);
    if (rc == ERROR_SUCCESS && type == REG_SZ) {
      buf[sizeof(buf) - 1] = '\0';
      return trim(buf);
    }
  }
  return "Unknown CPU";
#elif defined(__APPLE__)
  char buf[256];
  size_t size = sizeof(buf);
  if (sysctlbyname("machdep.cpu.brand_string", buf, &size, nullptr, 0) == 0 &&
      size > 1) {
    buf[sizeof(buf) - 1] = '\0';
    return trim(buf);
  }
  return "Unknown CPU";
#else
  FILE *f = std::fopen("/proc/cpuinfo", "r");
  if (f) {
    char line[512];
    while (std::fgets(line, sizeof(line), f)) {
      // x86 uses "model name"; many ARM boards use "Hardware" or "Model".
      const bool named = std::strncmp(line, "model name", 10) == 0 ||
                         std::strncmp(line, "Hardware", 8) == 0 ||
                         std::strncmp(line, "Model", 5) == 0;
      if (!named) continue;
      const char *colon = std::strchr(line, ':');
      if (!colon) continue;
      const std::string name = trim(colon + 1);
      if (!name.empty()) {
        std::fclose(f);
        return name;
      }
    }
    std::fclose(f);
  }
  return "Unknown CPU";
#endif
}

inline unsigned cpuThreads() {
  const unsigned n = std::thread::hardware_concurrency();
  return n ? n : 1;
}

inline unsigned long long ramBytes() {
#if defined(_WIN32)
  MEMORYSTATUSEX m;
  std::memset(&m, 0, sizeof(m));
  m.dwLength = sizeof(m);
  if (GlobalMemoryStatusEx(&m)) return (unsigned long long)m.ullTotalPhys;
  return 0;
#elif defined(__APPLE__)
  unsigned long long bytes = 0;
  size_t size = sizeof(bytes);
  if (sysctlbyname("hw.memsize", &bytes, &size, nullptr, 0) == 0) return bytes;
  return 0;
#else
  const long pages = sysconf(_SC_PHYS_PAGES);
  const long page = sysconf(_SC_PAGE_SIZE);
  if (pages > 0 && page > 0)
    return (unsigned long long)pages * (unsigned long long)page;
  return 0;
#endif
}

inline std::string osName() {
#if defined(_WIN32)
  std::string out = "Windows";
  HMODULE ntdll = GetModuleHandleA("ntdll.dll");
  if (ntdll) {
    typedef LONG(WINAPI * RtlGetVersionFn)(PRTL_OSVERSIONINFOW);
    RtlGetVersionFn fn =
        reinterpret_cast<RtlGetVersionFn>(reinterpret_cast<void *>(
            GetProcAddress(ntdll, "RtlGetVersion")));
    if (fn) {
      RTL_OSVERSIONINFOW vi;
      std::memset(&vi, 0, sizeof(vi));
      vi.dwOSVersionInfoSize = sizeof(vi);
      if (fn(&vi) == 0) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), " %lu.%lu (build %lu)",
                      (unsigned long)vi.dwMajorVersion,
                      (unsigned long)vi.dwMinorVersion,
                      (unsigned long)vi.dwBuildNumber);
        out += buf;
      }
    }
  }
  return out;
#elif defined(__APPLE__)
  struct utsname u;
  if (uname(&u) == 0)
    return std::string("macOS (Darwin ") + u.release + ", " + u.machine + ")";
  return "macOS";
#else
  std::string arch;
  struct utsname u;
  if (uname(&u) == 0) arch = std::string(u.sysname) + " " + u.release + " " + u.machine;
  std::string pretty;
  FILE *f = std::fopen("/etc/os-release", "r");
  if (f) {
    char line[256];
    while (std::fgets(line, sizeof(line), f)) {
      if (std::strncmp(line, "PRETTY_NAME=", 12) == 0) {
        pretty = trim(std::string(line + 12));
        if (pretty.size() >= 2 && pretty.front() == '"' && pretty.back() == '"')
          pretty = pretty.substr(1, pretty.size() - 2);
        break;
      }
    }
    std::fclose(f);
  }
  if (!pretty.empty()) return arch.empty() ? pretty : pretty + " (" + arch + ")";
  return arch.empty() ? "Unknown OS" : arch;
#endif
}

inline std::string formatRam(unsigned long long bytes) {
  if (bytes == 0) return "unknown";
  char buf[48];
  std::snprintf(buf, sizeof(buf), "%.1f GB",
                (double)bytes / (1024.0 * 1024.0 * 1024.0));
  return buf;
}

// One line for the console, printed on start. GPU strings are not known yet
// there; every scene prints them when its GL context is up and records them for
// the JSON export.
inline void printStartup(FILE *out) {
  std::fprintf(out, "Hardware: CPU %s (%u threads) | RAM %s | OS %s\n",
               cpuName().c_str(), cpuThreads(), formatRam(ramBytes()).c_str(),
               osName().c_str());
}

} // namespace hardware
