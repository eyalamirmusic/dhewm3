# OpenAL Soft - for the optional OpenAL sound backend
# (-DDHEWM3_SOUND_BACKEND=OpenAL) and the reverb test; the default MakeASound
# backend neither needs nor links it.
#
# The hosts get it from different places, and none of them is "the system
# OpenAL": macOS ships one, but it is deprecated and puts its headers in OpenAL/
# rather than the AL/ that dhewm3 (and every other openal-soft user) includes,
# and Windows ships none at all.
#
# So: macOS asks Homebrew where the keg-only openal-soft lives and finds its
# CMake config package there, and Windows and Linux use an installed one if
# there is one and otherwise fetch and build it like eacp. Either way what
# comes out is the OpenAL::OpenAL target the sound code links.

if(TARGET OpenAL::OpenAL)
	return()
endif()

if(APPLE)
	# Homebrew keeps openal-soft keg-only (macOS ships its own, deprecated, OpenAL),
	# so it isn't in CMake's default search path - add it if it's installed.
	find_program(BREW_EXECUTABLE brew)
	if(BREW_EXECUTABLE)
		execute_process(COMMAND "${BREW_EXECUTABLE}" --prefix openal-soft
		                OUTPUT_VARIABLE brew_openal_prefix
		                OUTPUT_STRIP_TRAILING_WHITESPACE
		                ERROR_QUIET)
		if(brew_openal_prefix)
			list(APPEND CMAKE_PREFIX_PATH "${brew_openal_prefix}")
		endif()
	endif()

	# Note: this deliberately requires openal-soft's CMake config package, for the
	# header-directory reason above.
	find_package(OpenAL REQUIRED CONFIG)
	return()
endif()

# An installed one still wins on Windows, for anyone who has one: a build against
# vcpkg's or a hand-built SDK should not silently fetch a second copy. Linux takes
# the same path: the distribution's openal-soft-devel (or libopenal-dev) installs
# the config package, and without it openal-soft is fetched like on Windows.
find_package(OpenAL QUIET CONFIG)
if(OpenAL_FOUND)
	message(STATUS "OpenAL Soft found at ${OpenAL_DIR}")
	return()
endif()

include(CPM)

set(OPENAL_GIT_TAG "1.24.3" CACHE STRING
	"The openal-soft tag to build against when there is no installed one.")

message(STATUS "No installed OpenAL Soft; fetching ${OPENAL_GIT_TAG}")

# Everything but the library itself is off: the router, the examples and the
# utilities are all things a game linking OpenAL has no use for, and each of them
# is a target that has to compile before dhewm3 can link.
CPMAddPackage(
	NAME openal-soft
	GITHUB_REPOSITORY kcat/openal-soft
	GIT_TAG ${OPENAL_GIT_TAG}
	OPTIONS
		"ALSOFT_EXAMPLES OFF"
		"ALSOFT_UTILS OFF"
		"ALSOFT_TESTS OFF"
		"ALSOFT_INSTALL OFF"
		"ALSOFT_INSTALL_CONFIG OFF"
		"ALSOFT_INSTALL_HRTF_DATA OFF"
		"ALSOFT_INSTALL_AMBDEC_PRESETS OFF"
		"ALSOFT_INSTALL_EXAMPLES OFF"
		"ALSOFT_INSTALL_UTILS OFF"
		"LIBTYPE SHARED"
)

# MSVC 14.52 reports C4161 "#pragma pack(pop...): more pops than pushes" in its
# own stdarg.h and the SDK's assert.h when they come after the copy of {fmt}
# (11.1.1) that openal-soft bundles - core/logging.h followed by <cstdarg> is
# enough. The preprocessed source pushes and pops in balance, so the pack state
# is fine and the warning is the compiler's; it is not dhewm3's code, and it is
# silenced for this target only. (cl only: clang-cl does not have the warning.)
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" AND TARGET OpenAL)
	target_compile_options(OpenAL PRIVATE /wd4161)
endif()

# clang (clang-cl on Windows) has two complaints about openal-soft 1.24.3 that
# land in nearly every one of its translation units, both from headers that
# all of them include:
# - -Wdeprecated-literal-operator: common/alnumeric.h declares its _i64, _z...
#   literals as `operator "" _z`, a spelling C++23 deprecated in favour of
#   `operator""_z`.
# - -Winvalid-offsetof: core/converter.h takes offsetof() of SampleConverter,
#   which is not standard-layout. Every supported compiler lays it out the way
#   the code expects; the warning is about what the standard guarantees.
# Neither is dhewm3's code, so they are silenced for openal-soft's own targets.
if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
	foreach(alsoft_target OpenAL alsoft.common)
		if(TARGET ${alsoft_target})
			target_compile_options(${alsoft_target} PRIVATE
				-Wno-deprecated-literal-operator -Wno-invalid-offsetof)
		endif()
	endforeach()
endif()

# openal-soft's own target is plain `OpenAL`; the namespaced name is what its
# installed config package exports, and older tags do not alias it in-tree.
if(NOT TARGET OpenAL::OpenAL)
	add_library(OpenAL::OpenAL ALIAS OpenAL)
endif()
