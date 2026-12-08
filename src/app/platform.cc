#include "app/platform.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <unistd.h>
#else
#include <unistd.h>
#endif

namespace neqsim {

namespace {

#if defined(__linux__)
// A "Name:   12345 kB" line of /proc/meminfo, in bytes.
std::uint64_t ReadMeminfo(const std::string& name) {
  std::ifstream file("/proc/meminfo");
  std::string line;
  while (std::getline(file, line)) {
    if (line.compare(0, name.size(), name) == 0 && line[name.size()] == ':') {
      std::istringstream fields(line.substr(name.size() + 1));
      std::uint64_t kilobytes = 0;
      fields >> kilobytes;
      return kilobytes * 1024;
    }
  }
  return 0;
}
#endif

}  // namespace

std::uint64_t AvailableMemoryBytes() {
#if defined(_WIN32)
  MEMORYSTATUSEX status;
  status.dwLength = sizeof(status);
  return GlobalMemoryStatusEx(&status) ? status.ullAvailPhys : 0;
#elif defined(__APPLE__)
  vm_statistics64_data_t statistics;
  mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
  if (host_statistics64(mach_host_self(), HOST_VM_INFO64,
                        reinterpret_cast<host_info64_t>(&statistics),
                        &count) != KERN_SUCCESS) {
    return 0;
  }
  const std::uint64_t page = static_cast<std::uint64_t>(sysconf(_SC_PAGESIZE));
  return (static_cast<std::uint64_t>(statistics.free_count) +
          statistics.inactive_count + statistics.purgeable_count) *
         page;
#elif defined(__linux__)
  return ReadMeminfo("MemAvailable");
#else
  return 0;
#endif
}

std::uint64_t TotalMemoryBytes() {
#if defined(_WIN32)
  MEMORYSTATUSEX status;
  status.dwLength = sizeof(status);
  return GlobalMemoryStatusEx(&status) ? status.ullTotalPhys : 0;
#elif defined(__APPLE__)
  std::uint64_t bytes = 0;
  std::size_t size = sizeof(bytes);
  return sysctlbyname("hw.memsize", &bytes, &size, nullptr, 0) == 0 ? bytes
                                                                    : 0;
#elif defined(__linux__)
  return ReadMeminfo("MemTotal");
#else
  return 0;
#endif
}

std::string ProcessorName() {
#if defined(_WIN32)
  HKEY key;
  if (RegOpenKeyExA(HKEY_LOCAL_MACHINE,
                    "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", 0,
                    KEY_READ, &key) == ERROR_SUCCESS) {
    char name[256] = {};
    DWORD size = sizeof(name);
    const bool ok = RegQueryValueExA(key, "ProcessorNameString", nullptr,
                                     nullptr, reinterpret_cast<LPBYTE>(name),
                                     &size) == ERROR_SUCCESS;
    RegCloseKey(key);
    if (ok) return name;
  }
  return "unknown";
#elif defined(__APPLE__)
  char name[256] = {};
  std::size_t size = sizeof(name);
  if (sysctlbyname("machdep.cpu.brand_string", name, &size, nullptr, 0) == 0) {
    return name;
  }
  return "unknown";
#elif defined(__linux__)
  std::ifstream file("/proc/cpuinfo");
  std::string line;
  while (std::getline(file, line)) {
    if (line.rfind("model name", 0) == 0) {
      const std::size_t colon = line.find(':');
      if (colon != std::string::npos) {
        std::string name = line.substr(colon + 1);
        name.erase(0, name.find_first_not_of(' '));
        return name;
      }
    }
  }
  return "unknown";
#else
  return "unknown";
#endif
}

std::string OperatingSystemName() {
#if defined(_WIN32)
  return "Windows";
#elif defined(__APPLE__)
  return "macOS";
#elif defined(__linux__)
  return "Linux";
#else
  return "unknown";
#endif
}

std::string FormatBytes(std::uint64_t bytes) {
  const char* const units[] = {"B", "KiB", "MiB", "GiB", "TiB"};
  double value = static_cast<double>(bytes);
  int unit = 0;
  while (value >= 1024.0 && unit < 4) {
    value /= 1024.0;
    ++unit;
  }
  char buffer[32];
  if (unit == 0 || value >= 100.0 || value == std::floor(value)) {
    std::snprintf(buffer, sizeof(buffer), "%.0f %s", value, units[unit]);
  } else {
    std::snprintf(buffer, sizeof(buffer), "%.1f %s", value, units[unit]);
  }
  return buffer;
}

std::string FormatSeconds(double seconds) {
  char buffer[48];
  if (!std::isfinite(seconds)) return "unknown";
  if (seconds < 1e-3) {
    std::snprintf(buffer, sizeof(buffer), "%.0f µs", seconds * 1e6);
  } else if (seconds < 1.0) {
    std::snprintf(buffer, sizeof(buffer), "%.1f ms", seconds * 1e3);
  } else if (seconds < 60.0) {
    std::snprintf(buffer, sizeof(buffer), "%.1f s", seconds);
  } else if (seconds < 3600.0) {
    std::snprintf(buffer, sizeof(buffer), "%d min %d s",
                  static_cast<int>(seconds / 60.0),
                  static_cast<int>(std::fmod(seconds, 60.0)));
  } else {
    std::snprintf(buffer, sizeof(buffer), "%.1f h", seconds / 3600.0);
  }
  return buffer;
}

}  // namespace neqsim
