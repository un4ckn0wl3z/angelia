cmake_minimum_required(VERSION 3.21)
project(Angelia VERSION 0.7.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets Network Sql)
find_package(Threads REQUIRED)

# sherpa-onnx (speech to text) comes with the onnxruntime that the text reading uses too
include(FetchContent)
set(SHERPA_URL https://github.com/k2-fsa/sherpa-onnx/releases/download/v2.0.4/sherpa-onnx-v2.0.4)
if(WIN32)
  FetchContent_Declare(sherpa URL ${SHERPA_URL}-win-x64-shared-MD-Release-no-tts.tar.bz2
    URL_HASH SHA256=1499cb2ef70798fec2cd9061ef7d632b4cd437bb6505d253d19f8fa4156bba24)
else()
  FetchContent_Declare(sherpa URL ${SHERPA_URL}-linux-x64-shared-no-tts.tar.bz2
    URL_HASH SHA256=cfcec5d93bf52bd3d4653fe766a6cf6018ca2986563a4245617b9353c1eb1327)
endif()
FetchContent_MakeAvailable(sherpa)

# PDFium opens PDF books
set(PDFIUM_URL https://github.com/bblanchon/pdfium-binaries/releases/download/chromium%2F8230/pdfium)
if(WIN32)
  FetchContent_Declare(pdfium URL ${PDFIUM_URL}-win-x64.tgz URL_HASH SHA256=87e9e231c61305fb571cd18e2fa19f9d95a2f3604bd2214a82153da9bfaebdfa)
else()
  FetchContent_Declare(pdfium URL ${PDFIUM_URL}-linux-x64.tgz URL_HASH SHA256=c6574db9540041abed514ec5ab51a764a281b9c36bee764b81397ac39ead63a8)
endif()
FetchContent_MakeAvailable(pdfium)

add_library(angelia_core STATIC
  src/ui.h
  src/langs.h src/langs.cpp
  src/config.h src/config.cpp
  src/downloads.h src/downloads.cpp
  src/translators.h src/translators.cpp
  src/capture.h src/capture_screen.cpp
  src/ocr.h src/ocr.cpp src/ocr_onnx.cpp
  src/audio.h
  src/speech.h src/speech.cpp
  src/memory.h src/memory.cpp
  src/live.h src/live.cpp
  src/files.h src/files.cpp
  src/glossary.h src/glossary.cpp
  src/page.h src/page.cpp
  src/book.h src/book.cpp
)
target_sources(angelia_core PRIVATE $<IF:$<BOOL:${WIN32}>,src/audio_win.cpp,src/audio_linux.cpp>)
target_include_directories(angelia_core PUBLIC src ${sherpa_SOURCE_DIR}/include ${pdfium_SOURCE_DIR}/include)
target_include_directories(angelia_core SYSTEM PRIVATE third_party/onnxruntime)
target_link_directories(angelia_core PUBLIC ${sherpa_SOURCE_DIR}/lib ${pdfium_SOURCE_DIR}/lib)
target_link_libraries(angelia_core PUBLIC Qt6::Core Qt6::Gui Qt6::Network Qt6::Sql Threads::Threads sherpa-onnx-c-api onnxruntime $<IF:$<BOOL:${WIN32}>,pdfium.dll.lib,pdfium>)
target_compile_definitions(angelia_core PUBLIC ANGELIA_VERSION="${PROJECT_VERSION}")
if(WIN32)
  target_link_libraries(angelia_core PUBLIC d3d11 dxgi dwmapi ole32 uuid)
  target_compile_definitions(angelia_core PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
endif()
if(MSVC)
  target_compile_options(angelia_core PUBLIC /utf-8 /permissive- /Zc:__cplusplus)
endif()

qt_add_executable(angelia WIN32
  src/main.cpp
  src/selftest.h src/selftest.cpp
  src/overlay.h src/overlay.cpp
  src/picker.h src/picker.cpp
  src/hotkeys.h src/hotkeys.cpp
  src/bookview.h src/bookview.cpp
  src/glossaryview.h src/glossaryview.cpp
  src/mainwindow.h src/mainwindow.cpp
)
target_link_libraries(angelia PRIVATE angelia_core Qt6::Widgets)
if(WIN32)
  target_link_libraries(angelia PRIVATE user32)
  set_target_properties(angelia PROPERTIES OUTPUT_NAME Angelia)
endif()

option(ANGELIA_TESTS "Build the tests" ON)
if(ANGELIA_TESTS)
  find_package(Qt6 REQUIRED COMPONENTS Test)
  enable_testing()
  add_executable(angelia_tests tests/test_core.cpp)
  target_link_libraries(angelia_tests PRIVATE angelia_core Qt6::Test)
  add_test(NAME core COMMAND angelia_tests)
endif()

if(WIN32) # the DLLs next to what's built
  foreach(t angelia angelia_tests)
    if(TARGET ${t})
      add_custom_command(TARGET ${t} POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${sherpa_SOURCE_DIR}/lib/onnxruntime.dll ${sherpa_SOURCE_DIR}/lib/onnxruntime_providers_shared.dll
        ${sherpa_SOURCE_DIR}/lib/sherpa-onnx-c-api.dll ${pdfium_SOURCE_DIR}/bin/pdfium.dll $<TARGET_FILE_DIR:${t}>)
    endif()
  endforeach()
endif()
