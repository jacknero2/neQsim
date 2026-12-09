#include "app/updates.h"

#include <algorithm>
#include <cctype>
#include <cstddef>

namespace neqsim {

namespace {

bool EndsWith(const std::string& text, const std::string& ending) {
  return text.size() >= ending.size() &&
         text.compare(text.size() - ending.size(), ending.size(), ending) == 0;
}

bool Contains(const std::string& text, const std::string& part) {
  return text.find(part) != std::string::npos;
}

// The numeric parts of a version: "v1.10.0-beta" gives 1, 10, 0.
std::vector<long long> VersionParts(const std::string& version) {
  std::string text = version;
  if (!text.empty() && (text[0] == 'v' || text[0] == 'V')) text.erase(0, 1);
  const std::size_t suffix = text.find_first_of("-+");
  if (suffix != std::string::npos) text.erase(suffix);
  std::vector<long long> parts;
  long long value = 0;
  bool digits = false;
  for (const char character : text) {
    if (std::isdigit(static_cast<unsigned char>(character))) {
      value = value * 10 + (character - '0');
      digits = true;
    } else if (character == '.') {
      parts.push_back(digits ? value : 0);
      value = 0;
      digits = false;
    } else {
      break;  // Anything else ends the number.
    }
  }
  parts.push_back(digits ? value : 0);
  return parts;
}

}  // namespace

int CompareVersions(const std::string& left, const std::string& right) {
  const std::vector<long long> a = VersionParts(left);
  const std::vector<long long> b = VersionParts(right);
  const std::size_t count = std::max(a.size(), b.size());
  for (std::size_t i = 0; i < count; ++i) {
    const long long x = i < a.size() ? a[i] : 0;
    const long long y = i < b.size() ? b[i] : 0;
    if (x != y) return x < y ? -1 : 1;
  }
  return 0;
}

int ChooseInstaller(const std::vector<std::string>& asset_names, const Platform& platform) {
  auto find = [&](auto&& accepts) {
    for (std::size_t i = 0; i < asset_names.size(); ++i) {
      if (accepts(asset_names[i])) return static_cast<int>(i);
    }
    return -1;
  };
  if (platform.system == "windows") {
    return find([](const std::string& name) {
      return EndsWith(name, ".exe") && Contains(name, "Windows");
    });
  }
  if (platform.system == "macos") {
    const std::string chip = platform.architecture == "arm64" ? "macOS-arm64" : "macOS-x64";
    return find([&](const std::string& name) { return EndsWith(name, ".dmg") && Contains(name, chip); });
  }
  if (platform.system == "linux" && platform.architecture == "x86_64") {
    auto app_image = [](const std::string& name) { return EndsWith(name, ".AppImage"); };
    if (platform.app_image) return find(app_image);
    // A .deb only for the same release: one built for another release may
    // need libraries this one does not have. Otherwise the AppImage, which
    // runs anywhere.
    if (!platform.linux_codename.empty()) {
      const std::string codename = "_" + platform.linux_codename + "_";
      const int deb = find([&](const std::string& name) {
        return EndsWith(name, ".deb") && Contains(name, codename);
      });
      if (deb >= 0) return deb;
    }
    return find(app_image);
  }
  return -1;
}

}  // namespace neqsim
