# Installing neQsim

Each installer contains neQsim Studio (the desktop application), the
`neqsim` command-line tool and the example gallery. The installers run on
any 64-bit CPU and use the AVX2 + FMA kernels when the CPU has them;
`neqsim version` says which kernels are in use.

## Windows 10 and 11

Run `neqsim-<version>-Windows-x64.exe`. It installs into
`C:\Program Files\neQsim`, adds neQsim Studio to the Start menu and the
desktop, opens `.nqs` files with it, and can put `neqsim` on the `PATH`
(tick the box). Uninstall from *Settings > Apps*.

The installer is not code-signed, so Windows may say "Windows protected
your PC". Click **More info**, then **Run anyway**.

The `.zip` is the same files without an installer: unzip anywhere and run
`bin\neqsim-studio.exe`.

## macOS 12 or later

Open `neqsim-<version>-macOS-arm64.dmg` (Apple silicon) or `…-x64.dmg`
(Intel) and drag **neQsim Studio** into Applications.

The application is not notarized by Apple (that needs a paid Apple
Developer ID), so the first time macOS says it "could not verify" the app
and refuses to open it. Click **Done**, then either:

- open *System Settings > Privacy & Security*, scroll down to the message
  about "neQsim Studio.app", click **Open Anyway** and confirm; or
- run once in Terminal:

  ```
  xattr -dr com.apple.quarantine "/Applications/neQsim Studio.app"
  ```

After that it opens normally. (On macOS 14 and earlier, right-clicking the
app and choosing **Open** also works; macOS 15 removed that.)

To use the command-line tool from a terminal:

```
sudo ln -s "/Applications/neQsim Studio.app/Contents/MacOS/neqsim" /usr/local/bin/neqsim
```

## Ubuntu and Debian

```
sudo apt install ./neqsim_<version>_<codename>_amd64.deb
```

Use the package built for your release (`jammy` for 22.04, `noble` for
24.04); `apt` installs the Qt libraries it needs. neQsim Studio appears in
the applications menu and opens `.nqs` files. Remove it with
`sudo apt remove neqsim`.

## Any other Linux

```
chmod +x neQsim_Studio-<version>-x86_64.AppImage
./neQsim_Studio-<version>-x86_64.AppImage
```

The AppImage carries its own Qt and runs on distributions from about 2022
on. (If it reports a missing `libfuse.so.2`, install `libfuse2`.)

## Checking an installation

*Help > Self-test* (or `neqsim selftest`) runs the simulator against known
answers; *Help > About* shows the exact build.

---

# Building from source

You need a C++20 compiler (GCC 11, Clang 14, Visual Studio 2022 or newer),
CMake 3.21 or newer, Ninja, and Qt 6.2 or newer (Widgets, Svg,
PrintSupport, Concurrent) for the application. OpenMP is used when found
(on macOS: `brew install libomp`).

```
cmake --preset release          # tuned for this machine (-march=native)
cmake --build --preset release
ctest --preset release
build/release-cmake/src/studio/neqsim-studio
```

Other presets: `debug` (address and undefined-behaviour sanitizers) and
`package` (for installers; see below). Without Qt, everything except the
application is built.

The Makefile remains the quickest way to work on the engine on Linux:
`make MODE=release test`, `make neqsim` (it does not build the application).

## Making the installers

```
cmake --preset package
cmake --build --preset package
ctest --preset package
cd build/package && cpack
```

`cpack` makes the installers for the system it runs on: a `.deb` and
`.tar.gz` on Linux (and an `.rpm` when `rpmbuild` is installed), a `.dmg`
on macOS, and an `.exe` installer and `.zip` on Windows. On Windows and macOS
it bundles Qt into the application (Qt 6.5 or newer is needed for that); on
Windows NSIS must be installed, on macOS the app is signed ad hoc unless
`-DNEQSIM_CODESIGN_IDENTITY="Developer ID Application: …"` is given.

The `package` preset sets `NEQSIM_CPU_TARGET=dispatch`: everything is
compiled for any CPU of the architecture, and on x86-64 the SIMD kernels
are compiled for AVX2 + FMA separately and chosen at start-up when the CPU
has them. (`native`, the default, is faster to build and slightly faster in
the scalar fallback, but the result only runs on CPUs like the build
machine's.)

The GitHub Actions workflow in `.github/workflows/build.yml` builds and
tests on Ubuntu 22.04 and 24.04, macOS (Apple silicon and Intel) and
Windows, makes every installer and the AppImage, and attaches them to a
release when a tag such as `v1.0.0` is pushed.

## Third-party components

neQsim Studio typesets formulas with
[JKQTMathText](https://github.com/jkriege2/JKQtPlotter) (LGPL 2.1), which
ships as a separate shared library next to the application (it may be
replaced), and its XITS fonts (SIL Open Font License 1.1). Their licences
are installed with the documentation; the sources are in
`third_party/jkqtmathtext`.

