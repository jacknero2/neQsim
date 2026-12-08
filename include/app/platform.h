// Facts about the machine: memory and processor, for cost estimates and
// run records. Each function has a Linux, macOS and Windows version.

#ifndef NEQSIM_APP_PLATFORM_H_
#define NEQSIM_APP_PLATFORM_H_

#include <cstdint>
#include <string>

namespace neqsim {

// Physical memory the system reports as available now, in bytes, or 0 if
// unknown.
std::uint64_t AvailableMemoryBytes();

// Total physical memory in bytes, or 0 if unknown.
std::uint64_t TotalMemoryBytes();

// Processor model name, e.g. "Intel(R) Core(TM) i5-9500", or "unknown".
std::string ProcessorName();

// Operating system name, e.g. "Linux", "macOS", "Windows".
std::string OperatingSystemName();

// Human-readable byte count: "256 MiB", "4.0 GiB".
std::string FormatBytes(std::uint64_t bytes);

// Human-readable duration: "820 µs", "3.4 ms", "12.5 s", "4 min 10 s".
std::string FormatSeconds(double seconds);

}  // namespace neqsim

#endif  // NEQSIM_APP_PLATFORM_H_
