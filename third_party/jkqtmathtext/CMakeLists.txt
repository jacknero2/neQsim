# JKQTMathText: renders LaTeX math with Qt's painter, so neQsim Studio
# typesets formulas without a TeX installation. Vendored from JKQtPlotter
# (https://github.com/jkriege2/JKQtPlotter, commit 9e9f0af): the
# jkqtcommon and jkqtmathtext sources and the XITS fonts only.
#
# It is LGPL 2.1 (see LICENSE), so it is built as a separate shared
# library that ships next to the application and can be replaced. The XITS
# fonts are under the SIL Open Font License (lib/jkqtmathtext/resources/
# xits/OFL.txt).

file(GLOB_RECURSE neqsim_jkqt_sources CONFIGURE_DEPENDS
  ${CMAKE_CURRENT_SOURCE_DIR}/lib/jkqtcommon/*.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/lib/jkqtmathtext/*.cpp)
qt_add_resources(neqsim_jkqt_fonts
  ${CMAKE_CURRENT_SOURCE_DIR}/lib/jkqtmathtext/resources/xits.qrc)

add_library(JKQTMathText SHARED ${neqsim_jkqt_sources} ${neqsim_jkqt_fonts})
set_target_properties(JKQTMathText PROPERTIES
  AUTOMOC ON
  CXX_STANDARD 17
  CXX_STANDARD_REQUIRED ON
  CXX_VISIBILITY_PRESET default)
target_include_directories(JKQTMathText PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/lib)
target_compile_definitions(JKQTMathText
  PUBLIC JKQTCOMMON_LIB_IN_DLL JKQTMATHTEXT_LIB_IN_DLL
         JKQTMATHTEXT_COMPILED_WITH_XITS
  PRIVATE JKQTCOMMON_LIB_EXPORT_LIBRARY JKQTMATHTEXT_LIB_EXPORT_LIBRARY)
target_link_libraries(JKQTMathText PUBLIC Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Xml)
if(MSVC)
  target_compile_options(JKQTMathText PRIVATE /utf-8 /W0)
else()
  target_compile_options(JKQTMathText PRIVATE -w)
endif()

if(APPLE)
  install(TARGETS JKQTMathText LIBRARY DESTINATION "neQsim Studio.app/Contents/Frameworks")
else()
  install(TARGETS JKQTMathText
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
endif()
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DOCDIR} RENAME JKQTMathText_LICENSE.txt)
install(FILES lib/jkqtmathtext/resources/xits/OFL.txt
  DESTINATION ${CMAKE_INSTALL_DOCDIR} RENAME XITS_FONT_LICENSE.txt)
