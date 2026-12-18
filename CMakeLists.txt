cmake_minimum_required(VERSION 3.16)
project(easyswitcher LANGUAGES C CXX)

if(NOT WIN32)
  message(FATAL_ERROR "EasySwitcher targets Windows 10/11 (Direct3D 11 + DeckLink COM API).")
endif()

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR
    "This is a 32-bit (x86) toolchain, but the NDI and DeckLink libraries are 64-bit. "
    "Open an 'x64 Native Tools Command Prompt for VS' (or run Launch-VsDevShell.ps1 -Arch amd64 -HostArch amd64), "
    "delete the build folder and configure again.")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(NDI_SDK_DIR "C:/Program Files/NDI/NDI 6 SDK" CACHE PATH "Root of the NDI SDK (contains Include/, Lib/, Bin/)")
set(DECKLINK_SDK_DIR "" CACHE PATH "DeckLink SDK Win/Include folder (contains DeckLinkAPI.idl). Optional.")

add_executable(switcher
  src/main.cpp src/host_ui.cpp src/mixer.cpp src/lowerthird.cpp src/ndi_io.cpp src/decklink_out.cpp src/gpu.cpp src/stream.cpp src/spout_in.cpp src/audio_in.cpp src/usb_in.cpp src/netif.cpp src/aes67.cpp src/display_out.cpp src/avoip.cpp
  src/app.rc)

# A windowed program (its own window and notification-area icon, no console), still starting at main().
set_target_properties(switcher PROPERTIES WIN32_EXECUTABLE TRUE)
if(MSVC)
  target_link_options(switcher PRIVATE /ENTRY:mainCRTStartup)
endif()

# Link the C++ runtime into the exe, so the target PC does not need the "Visual C++ Redistributable".
option(EASYSWITCHER_STATIC_CRT "Link the C++ runtime statically" ON)
if(MSVC AND EASYSWITCHER_STATIC_CRT)
  set_property(TARGET switcher PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# The version number is kept in the Companion module's package.json.
file(READ "${CMAKE_SOURCE_DIR}/companion-module-easyswitcher/package.json" _package)
string(REGEX MATCH "\"version\": *\"([0-9A-Za-z.+-]+)\"" _ "${_package}")
set(EASYSWITCHER_VERSION "${CMAKE_MATCH_1}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS companion-module-easyswitcher/package.json)

target_include_directories(switcher PRIVATE src third_party "${NDI_SDK_DIR}/Include")
target_compile_definitions(switcher PRIVATE EASYSWITCHER_VERSION="${EASYSWITCHER_VERSION}")
target_compile_definitions(switcher PRIVATE _WIN32_WINNT=0x0A00 NOMINMAX _CRT_SECURE_NO_WARNINGS)
if(MSVC)
  target_compile_options(switcher PRIVATE /utf-8)
endif()

find_package(Threads REQUIRED)
target_link_libraries(switcher PRIVATE Threads::Threads
  "${NDI_SDK_DIR}/Lib/x64/Processing.NDI.Lib.x64.lib"
  d3d11 dxgi d3dcompiler winmm ws2_32 ole32 oleaut32 avrt
  mfplat mf mfreadwrite mfuuid shell32 ole32 iphlpapi shcore comctl32 comdlg32 advapi32)

# Spout input (optional): point SPOUT_SDK_DIR at the Spout2 folder (the one containing SPOUTSDK/).
# Defaults to the Spout2-master folder in this repository when it is there.
set(_spout_default "")
if(EXISTS "${CMAKE_SOURCE_DIR}/Spout2-master/SPOUTSDK")
  set(_spout_default "${CMAKE_SOURCE_DIR}/Spout2-master")
endif()
set(SPOUT_SDK_DIR "${_spout_default}" CACHE PATH "Spout2 SDK folder (contains SPOUTSDK/). Optional: enables the Spout input.")
if(SPOUT_SDK_DIR)
  set(SP_DX "${SPOUT_SDK_DIR}/SPOUTSDK/SpoutDirectX/SpoutDX")
  set(SP_GL "${SPOUT_SDK_DIR}/SPOUTSDK/SpoutGL")
  set(SP_SRC "${SP_DX}/SpoutDX.cpp")
  foreach(f SpoutCopy SpoutDirectX SpoutFrameCount SpoutSenderNames SpoutSharedMemory SpoutUtils)
    if(EXISTS "${SP_GL}/${f}.cpp")
      list(APPEND SP_SRC "${SP_GL}/${f}.cpp")
    endif()
  endforeach()
  if(NOT EXISTS "${SP_DX}/SpoutDX.cpp")
    message(FATAL_ERROR "SPOUT_SDK_DIR does not contain SPOUTSDK/SpoutDirectX/SpoutDX/SpoutDX.cpp")
  endif()
  add_library(spout_dx STATIC ${SP_SRC})
  target_include_directories(spout_dx PUBLIC "${SP_DX}" "${SP_GL}")
  target_compile_definitions(spout_dx PRIVATE _CRT_SECURE_NO_WARNINGS)
  if(MSVC AND EASYSWITCHER_STATIC_CRT)
    set_property(TARGET spout_dx PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  endif()
  target_link_libraries(spout_dx PUBLIC d3d11 dxgi shlwapi version winmm)
  target_link_libraries(switcher PRIVATE spout_dx)
  target_compile_definitions(switcher PRIVATE HAVE_SPOUT)
endif()

# EasyAVoIP inputs, outputs and patching (optional): point EASYAVOIP_DIR at the EasyAVOIP repository. Defaults to the
# one next to this repository when it is there. Its library is built in, with the Windows encoder's source for H.265,
# and FFmpeg's libraries (EASYAVOIP_FFMPEG_DIR, a shared build with headers) go next to the program.
set(_avoip_default "")
if(EXISTS "${CMAKE_SOURCE_DIR}/../EasyAVOIP/lib/CMakeLists.txt")
  get_filename_component(_avoip_default "${CMAKE_SOURCE_DIR}/../EasyAVOIP" ABSOLUTE)
endif()
set(EASYAVOIP_DIR "${_avoip_default}" CACHE PATH "EasyAVOIP repository (contains lib/ and encoder/). Optional.")
set(AVOIP_DLLS "")
if(EASYAVOIP_DIR)
  set(EASYAVOIP_FFMPEG_DIR "${EASYAVOIP_DIR}/encoder/third_party/ffmpeg" CACHE PATH
      "FFmpeg shared build (with include/, lib/ and bin/) for EasyAVoIP")
  if(NOT EXISTS "${EASYAVOIP_FFMPEG_DIR}/include/libavcodec/avcodec.h")
    message(FATAL_ERROR
      "FFmpeg was not found in ${EASYAVOIP_FFMPEG_DIR}. Run EasyAVOIP's encoder/get-ffmpeg.ps1 once, or build without "
      "EasyAVoIP (-DEASYAVOIP_DIR=).")
  endif()
  if(MSVC AND EASYSWITCHER_STATIC_CRT)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  endif()
  add_subdirectory("${EASYAVOIP_DIR}/lib" easyavoip EXCLUDE_FROM_ALL)
  # Both programs carry cpp-httplib: a name of its own keeps the library's copy apart, whatever the versions.
  target_compile_definitions(easyavoip PRIVATE httplib=eav_httplib EASYAVOIP_VERSION="${EASYSWITCHER_VERSION}")

  # What uses the library's and the encoder's own headers, whose names clash with some of the switcher's
  set(_enc "${EASYAVOIP_DIR}/encoder/src")
  add_library(avoip_media STATIC src/avoip_media.cpp "${_enc}/encoder.cpp" "${_enc}/gpu.cpp" "${_enc}/util.cpp")
  target_include_directories(avoip_media PRIVATE src "${_enc}" third_party)
  target_include_directories(avoip_media SYSTEM PUBLIC "${EASYAVOIP_FFMPEG_DIR}/include")
  target_compile_definitions(avoip_media PRIVATE _WIN32_WINNT=0x0A00 NOMINMAX UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
  target_link_libraries(avoip_media PUBLIC easyavoip "${EASYAVOIP_FFMPEG_DIR}/lib/avcodec.lib"
    "${EASYAVOIP_FFMPEG_DIR}/lib/avutil.lib" d3d11 dxgi d3dcompiler shell32 ole32 avrt)
  if(MSVC)
    target_compile_options(avoip_media PRIVATE /utf-8)
  endif()
  target_link_libraries(switcher PRIVATE avoip_media)
  target_compile_definitions(switcher PRIVATE HAVE_EASYAVOIP)
  set_source_files_properties(src/avoip.cpp PROPERTIES COMPILE_DEFINITIONS "httplib=eav_httplib"
    INCLUDE_DIRECTORIES "${EASYAVOIP_DIR}/lib/src;${_enc}")

  file(GLOB AVOIP_DLLS "${EASYAVOIP_FFMPEG_DIR}/bin/avcodec-*.dll" "${EASYAVOIP_FFMPEG_DIR}/bin/avutil-*.dll"
       "${EASYAVOIP_FFMPEG_DIR}/bin/swresample-*.dll")
  add_custom_command(TARGET switcher POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${AVOIP_DLLS} $<TARGET_FILE_DIR:switcher> VERBATIM)
endif()

if(DECKLINK_SDK_DIR)
  target_compile_definitions(switcher PRIVATE HAVE_DECKLINK)
  if(EXISTS "${DECKLINK_SDK_DIR}/DeckLinkAPI.idl")
    # The Windows DeckLink SDK ships only the IDL. Generate DeckLinkAPI_h.h and DeckLinkAPI_i.c with MIDL.
    # MIDL needs the Visual C++ environment (run from a "Developer PowerShell for VS" window).
    set(DL_GEN "${CMAKE_BINARY_DIR}/decklink_gen")
    file(MAKE_DIRECTORY "${DL_GEN}")
    find_program(MIDL_EXE NAMES midl.exe)
    if(NOT MIDL_EXE)
      set(MIDL_EXE midl)
    endif()
    add_custom_command(
      OUTPUT "${DL_GEN}/DeckLinkAPI_h.h" "${DL_GEN}/DeckLinkAPI_i.c"
      COMMAND "${MIDL_EXE}" /nologo /env x64 /h DeckLinkAPI_h.h /iid DeckLinkAPI_i.c
              /proxy nul /dlldata nul /out "${DL_GEN}" /I "${DECKLINK_SDK_DIR}"
              "${DECKLINK_SDK_DIR}/DeckLinkAPI.idl"
      DEPENDS "${DECKLINK_SDK_DIR}/DeckLinkAPI.idl"
      WORKING_DIRECTORY "${DL_GEN}"
      COMMENT "MIDL: generating DeckLink COM headers"
      VERBATIM)
    target_sources(switcher PRIVATE src/decklink_guids.cpp "${DL_GEN}/DeckLinkAPI_h.h")
    set_source_files_properties(src/decklink_guids.cpp PROPERTIES OBJECT_DEPENDS "${DL_GEN}/DeckLinkAPI_i.c")
    target_include_directories(switcher PRIVATE "${DL_GEN}")
  elseif(EXISTS "${DECKLINK_SDK_DIR}/DeckLinkAPI_i.c" AND EXISTS "${DECKLINK_SDK_DIR}/DeckLinkAPI_h.h")
    # Already generated by hand
    target_include_directories(switcher PRIVATE "${DECKLINK_SDK_DIR}")
    target_sources(switcher PRIVATE src/decklink_guids.cpp)
  else()
    message(FATAL_ERROR
      "DECKLINK_SDK_DIR='${DECKLINK_SDK_DIR}' contains neither DeckLinkAPI.idl nor the generated "
      "DeckLinkAPI_h.h / DeckLinkAPI_i.c. Point it at the SDK's Win/Include folder (the one with DeckLinkAPI.idl).")
  endif()
endif()

# Put the NDI runtime DLL and the web UI next to the executable.
add_custom_command(TARGET switcher POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "${NDI_SDK_DIR}/Bin/x64/Processing.NDI.Lib.x64.dll" $<TARGET_FILE_DIR:switcher>
  COMMAND ${CMAKE_COMMAND} -E copy_directory
          "${CMAKE_SOURCE_DIR}/web" "$<TARGET_FILE_DIR:switcher>/web")

# ffmpeg.exe (streaming, recording, RTMP/SRT inputs) is shipped next to switcher.exe when FFMPEG_EXE is set.
# Defaults to ffmpeg.exe in the repository root when it is there.
set(_ffmpeg_default "")
if(EXISTS "${CMAKE_SOURCE_DIR}/ffmpeg.exe")
  set(_ffmpeg_default "${CMAKE_SOURCE_DIR}/ffmpeg.exe")
endif()
set(FFMPEG_EXE "${_ffmpeg_default}" CACHE FILEPATH "ffmpeg.exe to ship next to switcher.exe. Optional.")
if(FFMPEG_EXE)
  if(NOT EXISTS "${FFMPEG_EXE}")
    message(FATAL_ERROR "FFMPEG_EXE='${FFMPEG_EXE}' does not exist.")
  endif()
  add_custom_command(TARGET switcher POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${FFMPEG_EXE}" "$<TARGET_FILE_DIR:switcher>/ffmpeg.exe")
endif()

# ---- Packaging: `cmake --install <build folder> --prefix <folder>` writes a complete, ready-to-run copy
# (this is what package.ps1 and the installer use).
install(TARGETS switcher RUNTIME DESTINATION .)
install(FILES "${NDI_SDK_DIR}/Bin/x64/Processing.NDI.Lib.x64.dll" DESTINATION .)
install(FILES ${AVOIP_DLLS} DESTINATION .)
install(DIRECTORY web DESTINATION .)
if(FFMPEG_EXE)
  install(PROGRAMS "${FFMPEG_EXE}" DESTINATION . RENAME ffmpeg.exe)
endif()
install(FILES launch-multiview.bat README.md THIRD-PARTY.txt DESTINATION .)
# The module's source only: not node_modules, nor the build output (pkg, *.tgz), which is attached to each release.
install(DIRECTORY companion-module-easyswitcher DESTINATION .
  PATTERN "node_modules" EXCLUDE PATTERN "pkg" EXCLUDE PATTERN "*.tgz" EXCLUDE)
