cmake_minimum_required(VERSION 3.16)
project(minis_switcher LANGUAGES C CXX)

if(NOT WIN32)
  message(FATAL_ERROR "Mini Switcher targets Windows 10/11 (Direct3D 11 + DeckLink COM API).")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(NDI_SDK_DIR "C:/Program Files/NDI/NDI 6 SDK" CACHE PATH "Root of the NDI SDK (contains Include/, Lib/, Bin/)")
set(DECKLINK_SDK_DIR "./minis-switcher/decklink_gen" CACHE PATH "DeckLink SDK 'Win/include' folder (contains DeckLinkAPI_h.h and DeckLinkAPI_i.c). Optional.")

add_executable(switcher
  src/main.cpp src/mixer.cpp src/lowerthird.cpp src/ndi_io.cpp src/decklink_out.cpp src/gpu.cpp)

target_include_directories(switcher PRIVATE src third_party "${NDI_SDK_DIR}/Include")
target_compile_definitions(switcher PRIVATE _WIN32_WINNT=0x0A00 NOMINMAX _CRT_SECURE_NO_WARNINGS)
if(MSVC)
  target_compile_options(switcher PRIVATE /utf-8 /O2)
endif()

find_package(Threads REQUIRED)
target_link_libraries(switcher PRIVATE Threads::Threads
  "${NDI_SDK_DIR}/Lib/x64/Processing.NDI.Lib.x64.lib"
  d3d11 dxgi d3dcompiler winmm ws2_32 ole32 oleaut32)

if(DECKLINK_SDK_DIR)
  target_compile_definitions(switcher PRIVATE HAVE_DECKLINK)
  target_include_directories(switcher PRIVATE "${DECKLINK_SDK_DIR}")
  target_sources(switcher PRIVATE "${DECKLINK_SDK_DIR}/DeckLinkAPI_i.c")
endif()

# Put the NDI runtime DLL and the web UI next to the executable.
add_custom_command(TARGET switcher POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "${NDI_SDK_DIR}/Bin/x64/Processing.NDI.Lib.x64.dll" $<TARGET_FILE_DIR:switcher>
  COMMAND ${CMAKE_COMMAND} -E copy_directory
          "${CMAKE_SOURCE_DIR}/web" "$<TARGET_FILE_DIR:switcher>/web")
