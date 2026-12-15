# MakeASound - the audio device library the sound system plays through.
#
# https://github.com/eyalamirmusic/MakeASound (MIT), on miniaudio. dhewm3 uses
# its device I/O only - DeviceManager, through neo/sound/snd_makeasound.cpp,
# the one file that includes it - so everything else it can build is off:
# no MSampler, no Ogg Vorbis, no plugin formats, apps or tests, and the null
# MIDI backend (no Core MIDI / WinMM / ALSA dependency for a game that plays no
# MIDI). What comes out is the MakeASound target.
#
# It depends on eacp-core, which dhewm3 already has: CPM keys packages by name,
# and MakeASound asks for "eacp" exactly as CMake/Eacp.cmake added it, so the
# same checkout is reused rather than a second copy being fetched. Miro and
# ResEmbed are deduplicated the same way. CMake/Eacp.cmake has to have run first.
#
# Configure with -DCPM_MakeASound_SOURCE=<path> to build a local checkout.

if(TARGET MakeASound)
	return()
endif()

if(NOT TARGET eacp-core)
	message(FATAL_ERROR "CMake/MakeASound.cmake: include(Eacp) has to run first")
endif()

if(CMAKE_VERSION VERSION_LESS 3.31)
	message(FATAL_ERROR
		"MakeASound, the sound backend, needs CMake 3.31 or newer (this is ${CMAKE_VERSION}).")
endif()

include(CPM)

# develop: the output needs SPSCQueue::freeSlots(), which main does not have yet,
# and the web build its AudioWorklet backend (609d466, PR #170), which it links
# into the THREADS executable dhewm3 is there (neo/CMakeLists.txt)
set(MAKEASOUND_GIT_TAG "develop" CACHE STRING "The MakeASound branch, tag or commit to build against")

# MakeASound asks for find_package(eacp). With this directory on the module path,
# a case-insensitive file system (macOS, Windows) answers that with our
# FindEACP.cmake, which is there for imgui-eacp, and CMake warns about the case
# mismatch. Without it, MakeASound's own Findeacp.cmake runs, and its
# CPMAddPackage of eacp finds the one CMake/Eacp.cmake added - same result, no
# warning, the same on every file system.
set(_dhewm3_module_path ${CMAKE_MODULE_PATH})
list(REMOVE_ITEM CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}")

CPMAddPackage(
	NAME MakeASound
	GITHUB_REPOSITORY eyalamirmusic/MakeASound
	GIT_TAG ${MAKEASOUND_GIT_TAG}
	OPTIONS
		"MAKEASOUND_BUILD_DEVICES ON"
		"MAKEASOUND_BUILD_MSAMPLER OFF"
		"MAKEASOUND_BUILD_OGG_VORBIS OFF"
		"MAKEASOUND_BUILD_ALL OFF"
		"MAKEASOUND_BUILD_PLUGIN OFF"
		"MAKEASOUND_BUILD_HOSTING OFF"
		"MAKEASOUND_BUILD_VALIDATOR OFF"
		"MAKEASOUND_MIDI_BACKEND Null")

set(CMAKE_MODULE_PATH ${_dhewm3_module_path})
unset(_dhewm3_module_path)

if(NOT TARGET MakeASound)
	message(FATAL_ERROR "MakeASound was added but defines no MakeASound target")
endif()
