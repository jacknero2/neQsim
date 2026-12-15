# Installed files and installers, included at the end of the top-level
# CMakeLists.txt. `cpack` in a build folder makes, by platform:
#
#   Linux    neqsim_<version>_<arch>.deb (Ubuntu/Debian; uses the system's
#            Qt), a .tar.gz, and an .rpm when rpmbuild is installed. The
#            AppImage (any distribution) is made in CI with linuxdeploy.
#   macOS    neqsim-<version>-macOS-<arch>.dmg: "neQsim Studio.app" with
#            Qt bundled, to drag into Applications.
#   Windows  neqsim-<version>-Windows-x64.exe (an installer with Start menu
#            and desktop shortcuts, .nqs association and an uninstaller)
#            and a portable .zip.
#
# Build installers with NEQSIM_CPU_TARGET=dispatch (the "package" preset)
# so they run on every CPU and still use AVX2 where it exists.

set(neqsim_packaging ${PROJECT_SOURCE_DIR}/packaging)

# The installers want a .txt license file; LICENSE at the top of the
# repository is the one copy of the text.
set(neqsim_license_file ${PROJECT_BINARY_DIR}/LICENSE.txt)
configure_file(${PROJECT_SOURCE_DIR}/LICENSE ${neqsim_license_file} COPYONLY)

# ------------------------------------------------------------ data files
if(APPLE AND neqsim_has_gui)
  set(neqsim_data_destination "neQsim Studio.app/Contents/Resources")
  set(neqsim_doc_destination "neQsim Studio.app/Contents/Resources/doc")
else()
  set(neqsim_data_destination "${CMAKE_INSTALL_DATADIR}/neqsim")
  set(neqsim_doc_destination "${CMAKE_INSTALL_DOCDIR}")
endif()

install(DIRECTORY ${PROJECT_SOURCE_DIR}/examples/
  DESTINATION "${neqsim_data_destination}/examples"
  FILES_MATCHING PATTERN "*.nqs" PATTERN "*.qasm" PATTERN "*.txt"
  PATTERN "runs" EXCLUDE)
install(FILES ${PROJECT_SOURCE_DIR}/README.md ${neqsim_license_file}
  DESTINATION "${neqsim_doc_destination}")
if(EXISTS ${PROJECT_SOURCE_DIR}/docs)
  install(DIRECTORY ${PROJECT_SOURCE_DIR}/docs/
    DESTINATION "${neqsim_doc_destination}"
    FILES_MATCHING PATTERN "*.md" PATTERN "*.png")
endif()

# Desktop integration on Linux: menu entry, icon, and .nqs files opening in
# the application. (The system's triggers refresh the menus and MIME
# database after the package is installed.)
if(UNIX AND NOT APPLE AND neqsim_has_gui)
  install(FILES ${neqsim_packaging}/linux/org.neqsim.studio.desktop
    DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
  install(FILES ${neqsim_packaging}/linux/neqsim-mime.xml
    DESTINATION ${CMAKE_INSTALL_DATADIR}/mime/packages RENAME neqsim.xml)
  install(FILES ${neqsim_packaging}/icons/neqsim-studio.svg
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
  install(FILES ${neqsim_packaging}/icons/neqsim-studio-256.png
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps
    RENAME neqsim-studio.png)
  install(FILES ${neqsim_packaging}/icons/neqsim-studio-512.png
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/512x512/apps
    RENAME neqsim-studio.png)
endif()

# ------------------------------------------------------- runtime libraries
if(WIN32)
  # The C++ runtime, so no separate Visual C++ redistributable is needed.
  set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION ${CMAKE_INSTALL_BINDIR})
  set(CMAKE_INSTALL_UCRT_LIBRARIES ON)
  include(InstallRequiredSystemLibraries)
  # LLVM's OpenMP runtime (OpenMP_RUNTIME_MSVC llvm), which ships with
  # Visual Studio next to the compiler but is not part of the redistributable.
  if(MSVC AND OpenMP_CXX_FOUND)
    get_filename_component(neqsim_compiler_directory ${CMAKE_CXX_COMPILER} DIRECTORY)
    find_file(NEQSIM_OPENMP_RUNTIME
      NAMES libomp140.x86_64.dll libomp140.aarch64.dll
      HINTS ${neqsim_compiler_directory}
      PATH_SUFFIXES . ../../../../redist/x64/Microsoft.VC143.OpenMP.LLVM
      NO_DEFAULT_PATH)
    if(NEQSIM_OPENMP_RUNTIME)
      install(FILES ${NEQSIM_OPENMP_RUNTIME} DESTINATION ${CMAKE_INSTALL_BINDIR})
    else()
      message(WARNING "libomp140 (LLVM OpenMP runtime) not found next to the "
                      "compiler: installed programs may not start")
    endif()
  endif()
endif()

# macOS refuses to run modified, unsigned code on Apple silicon. After Qt
# is bundled, sign the application: with NEQSIM_CODESIGN_IDENTITY (a
# "Developer ID Application" certificate) for distribution, or ad hoc for
# the team's own machines.
if(APPLE AND neqsim_has_gui)
  set(NEQSIM_CODESIGN_IDENTITY "-" CACHE STRING
    "codesign identity for the macOS application ('-' signs ad hoc)")
  install(CODE "
    set(bundle \"\${CMAKE_INSTALL_PREFIX}/neQsim Studio.app\")
    set(options --force --deep --sign \"${NEQSIM_CODESIGN_IDENTITY}\")
    if(NOT \"${NEQSIM_CODESIGN_IDENTITY}\" STREQUAL \"-\")
      list(APPEND options --options runtime --timestamp)
    endif()
    execute_process(COMMAND codesign \${options} \"\${bundle}\" RESULT_VARIABLE result)
    if(NOT result EQUAL 0)
      message(FATAL_ERROR \"codesign failed for \${bundle}\")
    endif()
  ")
endif()

# ------------------------------------------------------------------ CPack
set(CPACK_PACKAGE_NAME "neqsim")
set(CPACK_PACKAGE_VENDOR "neQsim")
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
  "Quantum circuit and quantum annealing simulator (neQsim Studio and the neqsim tool)")
string(CONCAT CPACK_PACKAGE_DESCRIPTION
  "neQsim simulates quantum circuits and quantum annealing on a state vector, "
  "with fused, vectorized kernels. neQsim Studio edits program files (.nqs, "
  "with OpenQASM 3 gate syntax) beside a live circuit diagram, runs them, and "
  "shows states, results with error bars, numerical diagnostics and a "
  "convergence check. The neqsim command-line tool runs the same files.")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "neQsim")
set(CPACK_RESOURCE_FILE_LICENSE ${neqsim_license_file})
set(CPACK_PACKAGE_EXECUTABLES "neqsim-studio" "neQsim Studio")
set(CPACK_STRIP_FILES ON)
set(CPACK_PACKAGE_CHECKSUM SHA256)
set(CPACK_SOURCE_IGNORE_FILES "/build/" "/\\\\.git/" "/runs/")
set(NEQSIM_PACKAGE_MAINTAINER "Jack Nero <jnero@nd.edu>" CACHE STRING
  "Maintainer named in Linux packages")

if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64")
  set(neqsim_architecture "x64")
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64|ARM64")
  set(neqsim_architecture "arm64")
else()
  set(neqsim_architecture "${CMAKE_SYSTEM_PROCESSOR}")
endif()

if(WIN32)
  set(CPACK_GENERATOR "NSIS;ZIP")
  set(CPACK_PACKAGE_FILE_NAME "neqsim-${PROJECT_VERSION}-Windows-${neqsim_architecture}")
  set(CPACK_NSIS_PACKAGE_NAME "neQsim Studio ${PROJECT_VERSION}")
  set(CPACK_NSIS_DISPLAY_NAME "neQsim Studio")
  set(CPACK_NSIS_MUI_ICON ${neqsim_packaging}/icons/neqsim-studio.ico)
  set(CPACK_NSIS_MUI_UNIICON ${neqsim_packaging}/icons/neqsim-studio.ico)
  set(CPACK_NSIS_INSTALLED_ICON_NAME "bin\\\\neqsim-studio.exe")
  set(CPACK_NSIS_MUI_FINISHPAGE_RUN "neqsim-studio.exe")
  set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)
  set(CPACK_NSIS_MODIFY_PATH ON)  # Offers to put `neqsim` on the PATH.
  set(CPACK_NSIS_IGNORE_LICENSE_PAGE OFF)
  set(CPACK_CREATE_DESKTOP_LINKS "neqsim-studio")
  set(CPACK_NSIS_EXECUTABLES_DIRECTORY "bin")
  # Open .nqs files with neQsim Studio.
  set(CPACK_NSIS_EXTRA_INSTALL_COMMANDS "
    WriteRegStr HKCR '.nqs' '' 'neQsim.Program'
    WriteRegStr HKCR 'neQsim.Program' '' 'neQsim program'
    WriteRegStr HKCR 'neQsim.Program\\\\DefaultIcon' '' '$INSTDIR\\\\bin\\\\neqsim-studio.exe,0'
    WriteRegStr HKCR 'neQsim.Program\\\\shell\\\\open\\\\command' '' '\\\"$INSTDIR\\\\bin\\\\neqsim-studio.exe\\\" \\\"%1\\\"'
    System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0, p 0, p 0)'
  ")
  set(CPACK_NSIS_EXTRA_UNINSTALL_COMMANDS "
    DeleteRegKey HKCR 'neQsim.Program'
    DeleteRegKey HKCR '.nqs'
    System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0, p 0, p 0)'
  ")
elseif(APPLE)
  set(CPACK_GENERATOR "DragNDrop")
  set(CPACK_PACKAGE_FILE_NAME "neqsim-${PROJECT_VERSION}-macOS-${neqsim_architecture}")
  set(CPACK_DMG_VOLUME_NAME "neQsim Studio")
  set(CPACK_DMG_FORMAT "UDBZ")
  set(CPACK_PACKAGE_ICON ${neqsim_packaging}/icons/neqsim-studio.icns)
else()
  set(CPACK_GENERATOR "DEB;TGZ")
  find_program(NEQSIM_RPMBUILD rpmbuild)
  if(NEQSIM_RPMBUILD)
    list(APPEND CPACK_GENERATOR "RPM")
  endif()
  set(CPACK_PACKAGE_FILE_NAME "neqsim-${PROJECT_VERSION}-Linux-${neqsim_architecture}")
  set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
  set(CPACK_DEBIAN_PACKAGE_MAINTAINER "${NEQSIM_PACKAGE_MAINTAINER}")
  set(CPACK_DEBIAN_PACKAGE_SECTION "science")
  # Dependencies (Qt, OpenMP, the C++ runtime) are read from the binaries.
  set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
  # Qt's platform plugins (X11, Wayland) are only recommended by Qt itself;
  # without them the application cannot open a window.
  set(CPACK_DEBIAN_PACKAGE_DEPENDS "qt6-qpa-plugins")
  set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "qt6-svg-plugins, qt6-wayland")
  set(CPACK_RPM_FILE_NAME RPM-DEFAULT)
  set(CPACK_RPM_PACKAGE_LICENSE "MIT")
  set(CPACK_RPM_PACKAGE_GROUP "Applications/Engineering")
  set(CPACK_RPM_PACKAGE_AUTOREQ ON)
endif()

# The license is shown by the Windows installer, not as an agreement that
# has to be accepted before the macOS disk image opens (CMake's old
# behaviour, which also stops scripted mounting with hdiutil).
if(POLICY CMP0133)
  cmake_policy(SET CMP0133 NEW)
endif()
set(CPACK_DMG_SLA_USE_RESOURCE_FILE_LICENSE OFF)

include(CPack)
