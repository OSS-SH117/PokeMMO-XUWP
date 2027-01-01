cmake_minimum_required(VERSION 3.24)
project(PokeMMO-XUWP LANGUAGES CXX)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "WindowsStore")
  message(FATAL_ERROR "UWP project: use build.ps1, or -DCMAKE_SYSTEM_NAME=WindowsStore -DCMAKE_SYSTEM_VERSION=10.0")
endif()

# DLLs downloaded by the workflow or supplied by the user, placed at the root of the package.
file(GLOB DLLS CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/mesa/*.dll"
  "${CMAKE_CURRENT_SOURCE_DIR}/third_party/sdl/SDL3.dll")
foreach(dll mesa/opengl32.dll sdl/SDL3.dll)
  if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/${dll}")
    message(WARNING "third_party/${dll} is missing: the loader will not be able to start the game.")
  endif()
endforeach()
if(DLLS)
  set_source_files_properties(${DLLS} PROPERTIES VS_DEPLOYMENT_CONTENT 1)
endif()

file(GLOB LOGOS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/loader/Assets/*.png")
set_source_files_properties(${LOGOS} PROPERTIES VS_DEPLOYMENT_CONTENT 1 VS_DEPLOYMENT_LOCATION "Assets")
set(MANIFEST "${CMAKE_CURRENT_BINARY_DIR}/Package.appxmanifest")
configure_file(loader/Package.appxmanifest.in "${MANIFEST}" @ONLY)

add_executable(PokeMMO-XUWP WIN32
  loader/main.cpp loader/session.cpp loader/hooks.cpp loader/network.cpp loader/sdl.cpp loader/input.cpp loader/setup.cpp loader/zip.cpp loader/relay.cpp loader/storage.cpp
  loader/update.cpp loader/download.cpp loader/menu.cpp
  loader/session.h loader/hooks.h loader/network.h loader/sdl.h loader/input.h loader/setup.h loader/zip.h loader/relay.h loader/storage.h loader/update.h loader/download.h loader/menu.h
  src/platform.cpp src/journal.cpp src/pe.cpp src/image_loader.cpp src/diagnostic.cpp
  src/platform.h src/journal.h src/pe.h src/image_loader.h src/diagnostic.h
  "${MANIFEST}" ${LOGOS} ${DLLS})
target_compile_features(PokeMMO-XUWP PRIVATE cxx_std_20)
target_compile_options(PokeMMO-XUWP PRIVATE /W4 /permissive- /utf-8 /EHsc /bigobj)
target_link_libraries(PokeMMO-XUWP PRIVATE WindowsApp)
# The game runs on the window's thread, whose stack follows this value (1 MB by default).
target_link_options(PokeMMO-XUWP PRIVATE /STACK:16777216)
