cmake_minimum_required(VERSION 3.21)
project(PDFjord VERSION 1.0.0 LANGUAGES CXX RC)
set(APP_NAME "PDFjord") # the name people see
set(APP_AUTHOR "Volodymyr Kuksynok")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Widgets LinguistTools)

set(PDFIUM_DIR "${CMAKE_SOURCE_DIR}/third_party/pdfium")
add_library(pdfium SHARED IMPORTED)
set_target_properties(pdfium PROPERTIES
  IMPORTED_LOCATION "${PDFIUM_DIR}/bin/pdfium.dll"
  IMPORTED_IMPLIB "${PDFIUM_DIR}/lib/pdfium.dll.lib"
  INTERFACE_INCLUDE_DIRECTORIES "${PDFIUM_DIR}/include")

add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE QT_NO_CAST_TO_ASCII
  "APP_NAME=\"${APP_NAME}\"" "APP_VERSION=\"${PROJECT_VERSION}\""
  "APP_AUTHOR=\"${APP_AUTHOR}\"")
if(MSVC)
  add_compile_options(/W4 /utf-8 /permissive- /Zi $<$<CONFIG:Release>:/O2> $<$<CONFIG:Release>:/GL> $<$<CONFIG:Release>:/Gy>)
  add_link_options(/DEBUG $<$<CONFIG:Release>:/LTCG> $<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF> $<$<CONFIG:Release>:/INCREMENTAL:NO>)
endif()

# PDFium loads on the engine thread, in parallel with Qt starting up; the
# print dialog libraries load only when printing.
set(DELAY_LOAD /DELAYLOAD:pdfium.dll /DELAYLOAD:comdlg32.dll /DELAYLOAD:winspool.drv delayimp.lib)

add_library(engine STATIC src/PdfEngine.cpp src/PdfEngine.h src/FileSource.cpp src/FileSource.h)
target_include_directories(engine PUBLIC src)
target_link_libraries(engine PUBLIC Qt6::Gui pdfium gdi32 user32)

add_library(ui STATIC src/MainWindow.cpp src/MainWindow.h src/PdfView.cpp src/PdfView.h
  src/Icons.cpp src/Icons.h src/Theme.cpp src/Theme.h src/Language.cpp src/Language.h src/Shell.cpp src/Shell.h)
target_link_libraries(ui PUBLIC engine Qt6::Widgets comdlg32 winspool shell32 advapi32 ole32)
# After changing texts: cmake --build build/release --target update_translations
qt_add_translations(ui TS_FILE_BASE pdfjord TS_FILE_DIR i18n RESOURCE_PREFIX i18n
  SOURCE_TARGETS ui engine LUPDATE_OPTIONS -no-obsolete -locations none
  TS_FILES i18n/pdfjord_de.ts i18n/pdfjord_es.ts i18n/pdfjord_fr.ts i18n/pdfjord_pt.ts
    i18n/pdfjord_uk.ts)

add_executable(PDFjord WIN32 src/main.cpp src/app.rc)
target_link_libraries(PDFjord PRIVATE ui)
target_link_options(PDFjord PRIVATE ${DELAY_LOAD})

add_executable(engine_test EXCLUDE_FROM_ALL tests/engine_test.cpp)
target_link_libraries(engine_test PRIVATE engine)

# The window without a screen: Qt's "offscreen" platform, real engine.
find_package(Qt6 QUIET COMPONENTS Test)
if(TARGET Qt6::Test)
  add_executable(window_test EXCLUDE_FROM_ALL tests/window_test.cpp)
  target_link_libraries(window_test PRIVATE ui Qt6::Test)
endif()
