cmake_minimum_required(VERSION 3.30)

option(MACOS_APP_BUNDLE "Build a macOS sQLux.app bundle" OFF)

include(FetchContent)
include(CheckIPOSupported)

if(APPLE)
  # Must be set before project(). arm64 requires macOS 11 or later anyway.
  set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING
    "Minimum macOS version")
  if(MACOS_APP_BUNDLE)
    set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING
      "Architectures of the app bundle")
  endif()
endif()

project(sqlux C)

message(STATUS "Using toolchain file: ${CMAKE_TOOLCHAIN_FILE}.")

FetchContent_Declare(
  args
  GIT_REPOSITORY https://github.com/dmulholl/args.git
  GIT_TAG 3.3.0
)
FetchContent_MakeAvailable(args)
FetchContent_Declare(
  sds
  GIT_REPOSITORY https://github.com/antirez/sds.git
  GIT_TAG 2.0.0
)
FetchContent_MakeAvailable(sds)
FetchContent_Declare(
  inih
  GIT_REPOSITORY https://github.com/benhoyt/inih.git
  GIT_TAG r62
)
FetchContent_MakeAvailable(inih)

check_ipo_supported(RESULT ipo_supported OUTPUT ipo_error)

find_package(Git)
if(APPLE AND MACOS_APP_BUNDLE)
  # Static SDL3 built from source for the bundle's architectures, so the
  # app does not depend on a Homebrew SDL3 at runtime
  include(ExternalProject)
  if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
  endif()
  set(SDL3_VERSION 3.4.20)
  set(SDL3_PREFIX ${CMAKE_CURRENT_BINARY_DIR}/sdl3)
  string(REPLACE ";" "$<SEMICOLON>" SDL3_ARCHS "${CMAKE_OSX_ARCHITECTURES}")
  ExternalProject_Add(sdl3
    URL https://github.com/libsdl-org/SDL/releases/download/release-${SDL3_VERSION}/SDL3-${SDL3_VERSION}.tar.gz
    URL_HASH SHA256=f3bb06f55bed9557227a700af2ea62e49497ebdf58037732a731a5fb3ef8581f
    INSTALL_DIR ${SDL3_PREFIX}
    CMAKE_ARGS
      -DCMAKE_BUILD_TYPE=Release
      -DCMAKE_INSTALL_PREFIX=<INSTALL_DIR>
      -DCMAKE_OSX_ARCHITECTURES=${SDL3_ARCHS}
      -DCMAKE_OSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}
      -DCMAKE_C_FLAGS=-ffile-prefix-map=${CMAKE_CURRENT_BINARY_DIR}/=
      -DCMAKE_OBJC_FLAGS=-ffile-prefix-map=${CMAKE_CURRENT_BINARY_DIR}/=
      -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TEST_LIBRARY=OFF
      -DSDL_EXAMPLES=OFF
    BUILD_BYPRODUCTS ${SDL3_PREFIX}/lib/libSDL3.a)

  file(MAKE_DIRECTORY ${SDL3_PREFIX}/include)
  add_library(SDL3::SDL3 STATIC IMPORTED)
  set_target_properties(SDL3::SDL3 PROPERTIES
    IMPORTED_LOCATION ${SDL3_PREFIX}/lib/libSDL3.a
    INTERFACE_INCLUDE_DIRECTORIES ${SDL3_PREFIX}/include
    INTERFACE_LINK_LIBRARIES "-framework CoreMedia;-framework CoreVideo;\
-framework Cocoa;-weak_framework UniformTypeIdentifiers;-framework IOKit;\
-framework ForceFeedback;-framework Carbon;-framework CoreAudio;\
-framework AudioToolbox;-framework AVFoundation;-framework Foundation;\
-framework GameController;-framework Metal;-framework QuartzCore;\
-weak_framework CoreHaptics")
  add_dependencies(SDL3::SDL3 sdl3)
elseif(NOT ${CMAKE_SYSTEM_NAME} MATCHES "Emscripten")
  find_package(SDL3)
endif()

add_compile_options(
  -DLINUX
  -DUSE_IOSZ
  -DDO_GRAB
  -DNEWSERIAL
  -DSH_MEM
  -DXSCREEN
  -DEVM_SCR
  -D_GNU_SOURCE
  -DMOUSE
  -DQVFS
  -Wno-incompatible-pointer-types
)

if(${CMAKE_SYSTEM_NAME} MATCHES "Darwin")
  add_compile_options(
    -Wno-implicit-function-declaration
    -DIPDEV
    -DSERIAL
    -DUX_WAIT
    -DNEWPTY
  )
endif()

if(${CMAKE_SYSTEM_NAME} MATCHES "Linux")
  add_compile_options(
    -DIPDEV
    -DSERIAL
    -DUX_WAIT
    -DNEWPTY
  )
endif()

if(${CMAKE_SYSTEM_NAME} MATCHES "Windows")
  add_compile_options(
    -DIPDEV
    -DNO_LOCK
    -DNO_FORK
    -D_POSIX
    -mwindows
  )
endif()

# Use address sanitizer in Debug mode
if(${CMAKE_BUILD_TYPE} MATCHES "Debug")
  add_compile_options(-fsanitize=address)
endif()

add_custom_target(
  SubmarineGitVersion
  COMMAND
  ${CMAKE_COMMAND} -D GIT_EXECUTABLE=${GIT_EXECUTABLE} -D
  INPUT_FILE=${CMAKE_CURRENT_SOURCE_DIR}/version.c.in -D
  OUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/version.c -D
  CHANGELOG_FILE=${CMAKE_CURRENT_SOURCE_DIR}/CHANGELOG.md -P
  ${CMAKE_CURRENT_SOURCE_DIR}/generate_version.cmake
)

add_custom_target(
  GenerateDisk
  COMMAND
  qltools ${CMAKE_CURRENT_BINARY_DIR}/default_win1.win -fdd
  COMMAND
  qltools ${CMAKE_CURRENT_BINARY_DIR}/default_win1.win -w ${CMAKE_SOURCE_DIR}/examples/mdv1/BOOT
)

if(${CMAKE_SYSTEM_NAME} MATCHES "Emscripten")
  add_compile_options(
    -sUSE_SDL=3
  )
  add_link_options(
    -sMAXIMUM_MEMORY=2GB
    -sALLOW_MEMORY_GROWTH=1
    -sPTHREAD_POOL_SIZE=10
    -sUSE_SDL=3
    -lidbfs.js
    --preload-file=${CMAKE_SOURCE_DIR}/sqlux_wasm.ini@./sqlux.ini
    --preload-file=${CMAKE_SOURCE_DIR}/roms/Minerva_1.98a1.bin@./roms/Minerva_1.98a1.bin
    --preload-file=${CMAKE_SOURCE_DIR}/roms/TK232.rom@./roms/TK232.rom
    --preload-file=default_win1.win@./local/win1.win
  )
  configure_file(sqlux_wrapper_sample.html index.html COPYONLY)
endif()

include_directories(
  ${CMAKE_CURRENT_LIST_DIR}
  include/
  ${sds_SOURCE_DIR}/
  ${args_SOURCE_DIR}/src/
  ${inih_SOURCE_DIR}/
  ${SDL3_INCLUDE_DIRS})

add_executable(
  sqlux
  ${CMAKE_CURRENT_BINARY_DIR}/version.c
  ${args_SOURCE_DIR}/src/args.c
  ${inih_SOURCE_DIR}/ini.c
  ${sds_SOURCE_DIR}/sds.c
  src/SDL3main.c
  src/SDL3screen.c
  src/SDL3shader.c
  src/emulator_init.c
  src/emulator_options.c
  src/macos_support.c
  src/sqlux_hexdump.c
  src/sqlux_windows.c
  Init.c
  QDisk.c
  QL_basext.c
  QL_boot.c
  QL_cconv.c
  QL_config.c
  QL_driver.c
  QL_files.c
  QL_hardware.c
  QL_poll.c
  QL_screen.c
  QL_serial.c
  QL_sound.c
  QLip.c
  QLserio.c
  QLtraps.c
  QVFS.c
  Xscreen.c
  cycles68k.c
  dummies.c
  general.c
  ice.c
  iexl_general.c
  instructions_ao.c
  instructions_pz.c
  ipc.c
  mcs48.c
  mdv.c
  memaccess.c
  mmodes.c
  pty.c
  qict.c
  qimi.c
  qimsi.c
  qmtrap.c
  qsound.c
  qubide.c
  sqlux_bdi.c
  thor.c
  trace.c
  trump.c
  unixstuff.c
  util.c
  uxfile.c
  xc68.c
  xcodes.c
  xqlmouse.c
  zx8301.c
)

if(CMAKE_SYSTEM_NAME MATCHES "^(Linux|Darwin)$")
  target_sources(sqlux PRIVATE src/mcp_bridge.c)
  target_compile_definitions(sqlux PRIVATE SQLUX_MCP_BRIDGE)
  install(PROGRAMS tools/sqlux-mcp.py DESTINATION bin RENAME sqlux-mcp)
endif()

if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
  set_source_files_properties(${args_SOURCE_DIR}/src/args.c
    PROPERTIES COMPILE_OPTIONS -Wno-discarded-qualifiers)
endif()
set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/version.c
  PROPERTIES GENERATED TRUE)

add_dependencies(sqlux SubmarineGitVersion)
if(${CMAKE_SYSTEM_NAME} MATCHES "Emscripten")
  add_dependencies(sqlux GenerateDisk)
endif()

if(ipo_supported)
  # LTO breaks wasm build
  if(NOT ${CMAKE_SYSTEM_NAME} MATCHES "Emscripten")
    message(STATUS "IPO / LTO enabled")
    set_property(TARGET sqlux PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
  else()
    message(STATUS "IPO / LTO disabled on Emscripten")
  endif()
else()
  message(STATUS "IPO / LTO not supported: <${ipo_error}>")
endif()

if(${CMAKE_SYSTEM_NAME} MATCHES "Windows")
  target_sources(sqlux PRIVATE sQLuxLogo.rc)
endif()

if(${CMAKE_SYSTEM_NAME} MATCHES "Emscripten")
  target_sources(sqlux PRIVATE src/wasm_support.c)
endif()

if(${CMAKE_SYSTEM_NAME} MATCHES "Windows")
  target_link_libraries(sqlux SDL3::SDL3-static libssp.a libwsock32.a libwinpthread.a)
elseif(${CMAKE_SYSTEM_NAME} MATCHES "Emscripten")
else ()
  target_link_libraries(sqlux SDL3::SDL3 m)
endif()

if(APPLE)
  # Keep build machine paths out of the binary
  target_compile_options(sqlux PRIVATE
    "-ffile-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}/=")

  # The Apple linker no longer supports -s
  set_target_properties(sqlux PROPERTIES LINK_FLAGS_RELEASE
    "-Wl,-dead_strip -Wl,-x")
else()
  set_target_properties(sqlux PROPERTIES LINK_FLAGS_RELEASE -s)
endif()

if(APPLE AND MACOS_APP_BUNDLE)
  # The bundle version must be x.y.z, so take it from the last release tag
  execute_process(COMMAND ${GIT_EXECUTABLE} describe --tags --abbrev=0
      --exclude=latest
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    OUTPUT_VARIABLE SQLUX_GIT_TAG ERROR_QUIET
    OUTPUT_STRIP_TRAILING_WHITESPACE)
  string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" SQLUX_BUNDLE_VERSION
    "${SQLUX_GIT_TAG}")
  if(NOT SQLUX_BUNDLE_VERSION)
    set(SQLUX_BUNDLE_VERSION "0.0.0")
  endif()

  # Defaults copied to ~/Library/Application Support/sQLux on first launch
  set(SQLUX_BUNDLE_RESOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/macos/sQLux.icns
    ${CMAKE_CURRENT_SOURCE_DIR}/examples/sqlux.ini)
  target_sources(sqlux PRIVATE ${SQLUX_BUNDLE_RESOURCES})
  set_source_files_properties(${SQLUX_BUNDLE_RESOURCES} PROPERTIES
    MACOSX_PACKAGE_LOCATION Resources)
  set(SQLUX_RESOURCES_DIR $<TARGET_BUNDLE_CONTENT_DIR:sqlux>/Resources)
  foreach(dir roms examples/mdv1 examples/mdv2 examples/mdv3)
    get_filename_component(name ${dir} NAME)
    add_custom_command(TARGET sqlux POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/${dir} ${SQLUX_RESOURCES_DIR}/${name}
      VERBATIM)
  endforeach()

  set_target_properties(sqlux PROPERTIES
    MACOSX_BUNDLE TRUE
    OUTPUT_NAME sQLux
    MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/macos/Info.plist.in
    MACOSX_BUNDLE_EXECUTABLE_NAME sQLux
    MACOSX_BUNDLE_BUNDLE_NAME sQLux
    MACOSX_BUNDLE_GUI_IDENTIFIER org.sinclairql.sqlux
    MACOSX_BUNDLE_ICON_FILE sQLux.icns
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${SQLUX_BUNDLE_VERSION}
    MACOSX_BUNDLE_BUNDLE_VERSION ${SQLUX_BUNDLE_VERSION}
    MACOSX_BUNDLE_COPYRIGHT "sQLux contributors, see COPYRIGHT")

  # Ad-hoc sign the whole bundle so that it runs on Apple Silicon and
  # Gatekeeper sees a consistent seal. Override SQLUX_CODESIGN_IDENTITY with
  # a Developer ID for distribution.
  set(SQLUX_CODESIGN_IDENTITY "-" CACHE STRING "codesign identity")
  add_custom_command(TARGET sqlux POST_BUILD
    COMMAND codesign --force --deep --options runtime --timestamp=none
      --sign "${SQLUX_CODESIGN_IDENTITY}" $<TARGET_BUNDLE_DIR:sqlux>
    VERBATIM)
endif()

if(APPLE AND MACOS_APP_BUNDLE)
  install(TARGETS sqlux BUNDLE DESTINATION ${CMAKE_INSTALL_PREFIX})
else()
  install(TARGETS sqlux DESTINATION ${CMAKE_INSTALL_PREFIX}/bin/)
endif()
