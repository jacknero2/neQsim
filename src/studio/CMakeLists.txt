# neqsim-studio: the desktop application. Added by the top-level
# CMakeLists.txt when Qt 6 (Widgets, Svg, PrintSupport, Concurrent) is found.

set(CMAKE_AUTOMOC ON)

file(GLOB neqsim_studio_sources CONFIGURE_DEPENDS
  ${CMAKE_CURRENT_SOURCE_DIR}/*.cc)
file(GLOB neqsim_studio_headers CONFIGURE_DEPENDS
  ${PROJECT_SOURCE_DIR}/include/gui/*.h)

set(neqsim_packaging ${PROJECT_SOURCE_DIR}/packaging)
set(neqsim_platform_sources "")
if(WIN32)
  list(APPEND neqsim_platform_sources ${neqsim_packaging}/windows/neqsim-studio.rc)
elseif(APPLE)
  set(neqsim_icns ${neqsim_packaging}/icons/neqsim-studio.icns)
  set_source_files_properties(${neqsim_icns} PROPERTIES
    MACOSX_PACKAGE_LOCATION Resources)
  list(APPEND neqsim_platform_sources ${neqsim_icns})
endif()

qt_add_executable(neqsim-studio WIN32 MACOSX_BUNDLE
  ${neqsim_studio_sources}
  ${neqsim_studio_headers}
  ${neqsim_platform_sources})

# The window icon, on every platform.
qt_add_resources(neqsim-studio "icons"
  PREFIX "/icons"
  BASE ${neqsim_packaging}/icons
  FILES
    ${neqsim_packaging}/icons/neqsim-studio.svg
    ${neqsim_packaging}/icons/neqsim-studio-256.png)

# The reference manual (Help > Reference manual), from docs/reference.
file(GLOB neqsim_reference_pages CONFIGURE_DEPENDS
  ${PROJECT_SOURCE_DIR}/docs/reference/*.1
  ${PROJECT_SOURCE_DIR}/docs/reference/*.5
  ${PROJECT_SOURCE_DIR}/docs/reference/*.7)
qt_add_resources(neqsim-studio "reference"
  PREFIX "/reference"
  BASE ${PROJECT_SOURCE_DIR}/docs/reference
  FILES ${neqsim_reference_pages})

target_link_libraries(neqsim-studio PRIVATE
  neqsim_core
  JKQTMathText
  Qt6::Widgets
  Qt6::Svg
  Qt6::PrintSupport
  Qt6::Concurrent
  Qt6::Network)

# Where Help > Check for updates looks: a GitHub repository whose releases
# carry the installers (empty turns the check off).
set(NEQSIM_UPDATE_REPOSITORY "jacknero2/neQsim" CACHE STRING
    "GitHub repository (owner/name) whose releases the application checks for updates")
target_compile_definitions(neqsim-studio PRIVATE
  NEQSIM_UPDATE_REPOSITORY="${NEQSIM_UPDATE_REPOSITORY}")

# Where the example gallery is found: next to the sources during
# development; installed copies are found relative to the executable.
target_compile_definitions(neqsim-studio PRIVATE
  NEQSIM_SOURCE_EXAMPLES="${PROJECT_SOURCE_DIR}/examples"
  QT_NO_KEYWORDS)

# Find the math library installed next to it: lib/ beside bin/ on Linux.
if(UNIX AND NOT APPLE)
  set_target_properties(neqsim-studio PROPERTIES INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
endif()

if(APPLE)
  set_target_properties(neqsim-studio PROPERTIES
    OUTPUT_NAME "neQsim Studio"
    MACOSX_BUNDLE_INFO_PLIST ${neqsim_packaging}/macos/Info.plist.in
    MACOSX_BUNDLE_BUNDLE_NAME "neQsim Studio"
    MACOSX_BUNDLE_EXECUTABLE_NAME "neQsim Studio"
    MACOSX_BUNDLE_GUI_IDENTIFIER "org.neqsim.studio"
    MACOSX_BUNDLE_ICON_FILE neqsim-studio.icns
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION})
endif()

install(TARGETS neqsim-studio
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
  BUNDLE DESTINATION .)

# Copy Qt (and every other library the application needs) next to it, so
# the installed application runs on a machine without Qt: windeployqt on
# Windows, macdeployqt on macOS. Linux packages use the distribution's Qt
# instead (the AppImage is bundled by linuxdeploy in CI).
if(NEQSIM_DEPLOY_QT)
  if(APPLE)
    set(neqsim_studio_executable "$<TARGET_FILE_NAME:neqsim-studio>.app")
    set(neqsim_additional_executables
      "$<TARGET_FILE_NAME:neqsim-studio>.app/Contents/MacOS/$<TARGET_FILE_NAME:neqsim>")
  else()
    set(neqsim_studio_executable
      "${CMAKE_INSTALL_BINDIR}/$<TARGET_FILE_NAME:neqsim-studio>")
    set(neqsim_additional_executables "")
  endif()
  qt_generate_deploy_script(
    TARGET neqsim-studio
    OUTPUT_SCRIPT neqsim_deploy_script
    CONTENT "
qt_deploy_runtime_dependencies(
  EXECUTABLE \"${neqsim_studio_executable}\"
  ADDITIONAL_EXECUTABLES \"${neqsim_additional_executables}\"
  GENERATE_QT_CONF
  NO_TRANSLATIONS)
")
  install(SCRIPT ${neqsim_deploy_script})
endif()
