// Tests for the update decisions: version order and choosing the installer
// that suits this computer.
//
// Build and run:  make tests/updates && ./build/debug/bin/tests/updates
// All test programs:  make test

#include <string>
#include <vector>

#include "app/updates.h"
#include "testing/test_framework.h"

namespace quantum {
namespace {

using neqsim::ChooseInstaller;
using neqsim::CompareVersions;
using neqsim::Platform;
using testing::TestContext;

void TestVersions(TestContext& test) {
  test.Expect(CompareVersions("1.0.0", "1.0.0") == 0, "Equal versions");
  test.Expect(CompareVersions("v1.1.0", "1.0.0") > 0, "A leading v is ignored");
  test.Expect(CompareVersions("1.10.0", "1.9.2") > 0, "Parts compare as numbers, not text");
  test.Expect(CompareVersions("1.0", "1.0.0") == 0, "Missing parts count as zero");
  test.Expect(CompareVersions("1.0.1", "1.0.0-beta") > 0, "Suffixes are ignored");
  test.Expect(CompareVersions("0.9.9", "1.0.0") < 0, "An older version is before");
  test.Expect(CompareVersions("2", "10") < 0, "Single numbers compare numerically");
}

void TestInstallers(TestContext& test) {
  const std::vector<std::string> assets = {
      "neqsim-1.1.0-Windows-x64.exe",      "neqsim-1.1.0-Windows-x64.zip",
      "neqsim-1.1.0-macOS-arm64.dmg",      "neqsim-1.1.0-macOS-x64.dmg",
      "neqsim_1.1.0_jammy_amd64.deb",      "neqsim_1.1.0_noble_amd64.deb",
      "neQsim_Studio-1.1.0-x86_64.AppImage"};
  test.Expect(ChooseInstaller(assets, Platform{"windows", "x86_64", "", false}) == 0,
              "Windows gets the .exe installer");
  test.Expect(ChooseInstaller(assets, Platform{"macos", "arm64", "", false}) == 2,
              "Apple silicon gets the arm64 disk image");
  test.Expect(ChooseInstaller(assets, Platform{"macos", "x86_64", "", false}) == 3,
              "An Intel Mac gets the x64 disk image");
  test.Expect(ChooseInstaller(assets, Platform{"linux", "x86_64", "noble", false}) == 5,
              "Ubuntu 24.04 gets the noble .deb");
  test.Expect(ChooseInstaller(assets, Platform{"linux", "x86_64", "questing", false}) == 6,
              "A release without its own .deb gets the AppImage");
  test.Expect(ChooseInstaller(assets, Platform{"linux", "x86_64", "jammy", true}) == 6,
              "An AppImage is replaced by an AppImage");
  test.Expect(ChooseInstaller(assets, Platform{"linux", "arm64", "noble", false}) == -1,
              "No installer for an unsupported computer");
  test.Expect(ChooseInstaller({}, Platform{"windows", "x86_64", "", false}) == -1,
              "A release without assets offers none");
}

const testing::TestCase kTestCases[] = {
    {"Version order", TestVersions},
    {"Choosing the installer", TestInstallers},
};

}  // namespace
}  // namespace quantum

int main() {
  return quantum::testing::RunTestSuite("Updates", quantum::kTestCases);
}
