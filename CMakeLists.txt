# dhewm3 - a Doom 3 source port, on the eacp platform layer.
#
# This fork supports macOS, Windows and Linux.
# The actual buildsystem lives in neo/, this file just wires it up so that
# `cmake -B build` works from the repository root.

cmake_minimum_required(VERSION 3.21)

# The oldest macOS the build runs on. Set before project(), where CMake's Darwin
# module would otherwise create the entry empty and every binary would target
# the SDK of the machine that built it; eacp and MakeASound only fill it in when
# it is empty, so they keep this. A -DCMAKE_OSX_DEPLOYMENT_TARGET=... or the
# MACOSX_DEPLOYMENT_TARGET environment variable still wins. APPLE is not known
# yet here, so this goes by the host, minus cross builds (the web build).
if(CMAKE_HOST_APPLE AND NOT DEFINED CMAKE_SYSTEM_NAME
		AND NOT CMAKE_TOOLCHAIN_FILE MATCHES "Emscripten"
		AND NOT DEFINED ENV{MACOSX_DEPLOYMENT_TARGET}
		AND NOT CMAKE_OSX_DEPLOYMENT_TARGET)
	set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS version")
endif()

project(dhewm3
	VERSION 1.5.5
	DESCRIPTION "A source port of Doom 3"
	HOMEPAGE_URL "https://dhewm3.org/"
	LANGUAGES C CXX
)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/CMake")

# The browser build (Emscripten, wasm32, WebGPU). eacp's CMake/Web.cmake turns on
# wasm's own exceptions for eacp's directory, but every object in a web link has
# to agree on the exception model, so it is set here, before any dependency or
# target exists, for the whole tree. The web host itself is neo/sys/web/.
if(EMSCRIPTEN)
	add_compile_options(-fwasm-exceptions)
	add_link_options(-fwasm-exceptions)

	# Nothing here uses C++20 modules, and the scan for them runs without the
	# include paths Emscripten's ports (--use-port=emdawnwebgpu) add at compile
	# time, so it fails on eacp's WebGPU headers. eacp turns it off itself
	# when it is the top-level project.
	set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

	# The engine's wasm is tens of megabytes: keep it beside the .js rather
	# than embedded in it, so the browser can compile it while it streams.
	set(EACP_WEB_SINGLE_FILE OFF CACHE BOOL "Embed each web app's wasm in its .js, for file://")
endif()

include(Eacp)

# After Eacp, and not only because it depends on it: its find_package(EACP) has
# to find CMake/FindEACP.cmake here rather than its own, which fetches a second
# copy of eacp under a different CPM name.
include(ImGuiEacp)

# The sound backend. MakeASound is Doom 3's own software mixer (revived) with a
# software EAX reverb, played through MakeASound's device I/O; OpenAL is OpenAL
# Soft doing the mixing, spatialization (with HRTF) and EFX reverb. A build has
# exactly one of them, and the MakeASound one neither needs nor links OpenAL.
set(DHEWM3_SOUND_BACKEND "MakeASound" CACHE STRING "The sound backend: MakeASound (software mixer) or OpenAL")
set_property(CACHE DHEWM3_SOUND_BACKEND PROPERTY STRINGS MakeASound OpenAL)
if(NOT DHEWM3_SOUND_BACKEND MATCHES "^(MakeASound|OpenAL)$")
	message(FATAL_ERROR "DHEWM3_SOUND_BACKEND is '${DHEWM3_SOUND_BACKEND}'; use MakeASound or OpenAL")
endif()
message(STATUS "Sound backend: ${DHEWM3_SOUND_BACKEND}")

# Here rather than in neo/, like eacp, so it is configured with its own flags and
# not with the Doom 3 code's warning and floating point options.
if(DHEWM3_SOUND_BACKEND STREQUAL "MakeASound")
	include(MakeASound)
endif()

add_subdirectory(neo)
