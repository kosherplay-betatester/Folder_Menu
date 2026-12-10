cmake_minimum_required(VERSION 3.20)
project(FolderMenu VERSION 0.2.0 LANGUAGES CXX RC)

if(NOT MSVC)
  message(FATAL_ERROR "FolderMenu builds with MSVC only.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Static CRT (/MT), no exceptions, no RTTI.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
string(REPLACE "/EHsc" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
string(REPLACE "/GR" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")

add_executable(FolderMenu WIN32
  src/main.cpp
  src/resident.cpp
  src/menu.cpp
  src/icons.cpp
  src/listing.cpp
  src/settings.cpp
  src/setup.cpp
  src/trace.cpp
  src/util.cpp
  res/FolderMenu.rc
  res/FolderMenu.manifest
)

target_compile_definitions(FolderMenu PRIVATE
  UNICODE _UNICODE
  WIN32_LEAN_AND_MEAN NOMINMAX
  _HAS_EXCEPTIONS=0
  _WIN32_WINNT=0x0A00 WINVER=0x0A00
)

target_compile_options(FolderMenu PRIVATE
  /W4 /permissive- /utf-8
  /EHs-c- /GR-
  /Gy /Gw
  $<$<CONFIG:Release>:/O2>
)

# /GL + /LTCG
set_target_properties(FolderMenu PROPERTIES
  INTERPROCEDURAL_OPTIMIZATION_RELEASE ON
  RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_SOURCE_DIR}/bin"
  RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${CMAKE_SOURCE_DIR}/bin"
  RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${CMAKE_SOURCE_DIR}/bin"
  RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_SOURCE_DIR}/bin/debug"
)

target_link_libraries(FolderMenu PRIVATE
  kernel32 user32 gdi32 imm32 advapi32 shell32 ole32 shlwapi uxtheme comctl32 delayimp
)

# The stub path must never load the shell DLLs, so everything heavy is
# delay-loaded. LNK4199 = "delay-load DLL has no imports yet" (later steps).
target_link_options(FolderMenu PRIVATE
  /DELAYLOAD:shell32.dll
  /DELAYLOAD:ole32.dll
  /DELAYLOAD:shlwapi.dll
  /DELAYLOAD:uxtheme.dll
  /DELAYLOAD:comctl32.dll
  /DELAYLOAD:imm32.dll
  /DELAYLOAD:advapi32.dll
  /IGNORE:4199
  $<$<CONFIG:Release>:/OPT:REF>
  $<$<CONFIG:Release>:/OPT:ICF>
  $<$<CONFIG:Release>:/INCREMENTAL:NO>
)
