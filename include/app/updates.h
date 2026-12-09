// Deciding about updates: whether a released version is newer than this
// one, and which of a release's installers suits this computer. The
// application asks GitHub for the latest release; these are the parts of
// that decision that do not need the network.
#ifndef NEQSIM_APP_UPDATES_H_
#define NEQSIM_APP_UPDATES_H_

#include <string>
#include <vector>

namespace neqsim {

// Compares dotted version numbers part by part, numerically: "1.10.0" is
// after "1.9.2". A leading "v" and anything from a "-" or "+" on (such as
// "-beta") are ignored; missing parts count as 0. Returns a negative
// number, 0 or a positive number as `left` is before, equal to or after
// `right`.
int CompareVersions(const std::string& left, const std::string& right);

// What kind of computer this is, for choosing an installer.
struct Platform {
  std::string system;          // "windows", "macos" or "linux".
  std::string architecture;    // "x86_64" or "arm64".
  std::string linux_codename;  // e.g. "noble" (Ubuntu 24.04); empty if unknown.
  bool app_image = false;      // Running from an AppImage.
};

// The index in `asset_names` of the installer to download for `platform`,
// or -1 if none suits (then the release page is offered instead). Names
// follow the release workflow: neqsim-<v>-Windows-x64.exe,
// neqsim-<v>-macOS-arm64.dmg / -x64.dmg, neqsim_<v>_<codename>_amd64.deb,
// neQsim_Studio-<v>-x86_64.AppImage.
int ChooseInstaller(const std::vector<std::string>& asset_names, const Platform& platform);

}  // namespace neqsim

#endif  // NEQSIM_APP_UPDATES_H_
