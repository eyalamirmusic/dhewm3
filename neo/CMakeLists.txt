# dhewm3 - a Doom 3 source port, on the eacp platform layer.
#
# Supported targets: macOS, Windows, Linux and the web (WebAssembly, Emscripten).
# Everything is driven from the repository root, see ../CMakeLists.txt.

# dhewm3 used to be configured by pointing CMake at neo/ directly. That still half-works
# (CMake makes up a project for you), but it skips ../CMakeLists.txt and with it the
# universal-binary setup, so it would quietly produce a single-architecture build.
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
	message(FATAL_ERROR "Configure from the repository root, not from neo/, e.g. `cmake -B build`")
endif()

# Three hosts, one platform layer. eacp owns the window, the input, the GPU and
# the main loop on all of them, and sys/eacp/Sys.cpp is the Sys_ layer they
# share on top of eacp - the paths, the directories, the DLLs, the clipboard.
# What differs is what eacp has no word for - the clock, the crash handlers,
# the console - which is sys/posix/ (plus sys/eacp/Platform-Apple.mm on macOS
# and iOS) and sys/win32/ on Windows. See the port's plan at
# `git show b2212f9:plan.md`, Phase 2 step 11.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	set(D3_LINUX ON)
endif()

# The browser: Emscripten, wasm32, eacp's WebGPU host. The Sys_ layer is
# sys/posix/ plus sys/web/, with no threads, no sockets and no dynamic libraries.
if(EMSCRIPTEN)
	set(D3_WEB ON)
endif()

# iOS and iPadOS (-DCMAKE_SYSTEM_NAME=iOS, Xcode generator): eacp's UIKit host
# and Metal, the same as macOS above the Sys_ layer. The Sys_ layer is
# macOS's, with the app's sandbox containers for paths, plus sys/ios/ for the
# touch controls and the app's lifecycle. APPLE is set too, so everything
# Apple-wide applies.
if(IOS)
	set(D3_IOS ON)
endif()

if(NOT APPLE AND NOT WIN32 AND NOT D3_LINUX AND NOT D3_WEB)
	message(FATAL_ERROR "This fork of dhewm3 supports macOS, iOS, Windows, Linux and the web; there is no eacp host for this platform.")
endif()

if(APPLE)
	# sys/eacp/ and sys/ios/ contain Objective-C(++) sources
	enable_language(OBJC)
	enable_language(OBJCXX)
endif()

include(CheckCXXCompilerFlag)
include(CheckLinkerFlag)

# --------------------------------------------------------------------------- #
# Options
# --------------------------------------------------------------------------- #

option(CORE				"Build the dhewm3 executable" ON)
option(BASE				"Build the base game code (Doom 3)" ON)
option(D3XP				"Build the d3xp game code (Resurrection of Evil)" ON)
option(HARDLINK_GAME	"Compile the game code into the executable instead of separate game libraries" OFF)
option(REPRODUCIBLE_BUILD "Replace __DATE__ and __TIME__ with hardcoded values for reproducible builds" OFF)
option(DHEWM3_BUILD_REVERB_TEST "Build reverbtest, which compares the software reverb with OpenAL Soft's" OFF)

if(NOT MSVC)
	option(ASAN			"Enable the Address Sanitizer" OFF)
	option(UBSAN		"Enable the Undefined Behavior Sanitizer (implies HARDLINK_GAME)" OFF)

	if(UBSAN AND NOT HARDLINK_GAME)
		message(STATUS "UBSAN requires linking the gamecode into the executable, enabling HARDLINK_GAME")
		set(HARDLINK_GAME ON)
	endif()
endif()

# A page loads no dynamic libraries, so the game code is compiled into the
# executable - and only the base game, which is also what the demo runs.
if(D3_WEB)
	set(HARDLINK_GAME ON)
	set(D3XP OFF)
endif()

# Nor does an iOS app: it may not dlopen code that is not part of its signed
# bundle, so the game code is compiled into the executable here too.
if(D3_IOS)
	set(HARDLINK_GAME ON)
	set(D3XP OFF)
endif()

get_property(is_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(NOT is_multi_config AND NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE "RelWithDebInfo" CACHE STRING "Build type" FORCE)
	set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS Debug Release RelWithDebInfo MinSizeRel)
endif()

# Dear ImGui (used for the dhewm3 settings menu) needs C++11.
set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# --------------------------------------------------------------------------- #
# Dependencies
# --------------------------------------------------------------------------- #

# Homebrew's on macOS, fetched and built on Windows - ../CMake/OpenALSoft.cmake
# says why the two differ. Either way this defines OpenAL::OpenAL.
# DHEWM3_SOUND_BACKEND (top-level CMakeLists.txt) decides who needs it: the game
# with the OpenAL backend; with the MakeASound backend only reverbtest, which
# measures the software reverb against OpenAL Soft's and is off by default.
if(DHEWM3_SOUND_BACKEND STREQUAL "OpenAL" OR DHEWM3_BUILD_REVERB_TEST)
	include(OpenALSoft)
endif()

# The iOS SDK has no libcurl, and a host one found by mistake would not link.
if(NOT D3_IOS)
	find_package(CURL)
endif()
if(CURL_FOUND)
	message(STATUS "libcurl found, server downloads enabled")
else()
	message(STATUS "libcurl not found, server downloads won't be available (dhewm3 works fine without it)")
endif()

# A universal binary needs universal dependencies, and neither Homebrew nor vcpkg
# ships those - catch that at configure time instead of at link time.
function(check_universal_dependency target)
	list(LENGTH CMAKE_OSX_ARCHITECTURES num_archs)
	if(num_archs LESS 2 OR NOT TARGET ${target})
		return()
	endif()
	get_target_property(lib ${target} IMPORTED_LOCATION)
	if(NOT lib)
		get_target_property(configs ${target} IMPORTED_CONFIGURATIONS)
		list(GET configs 0 config)
		get_target_property(lib ${target} IMPORTED_LOCATION_${config})
	endif()
	if(NOT lib OR NOT EXISTS "${lib}")
		return()
	endif()
	execute_process(COMMAND lipo -archs "${lib}" OUTPUT_VARIABLE have OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
	separate_arguments(have)
	foreach(arch IN LISTS CMAKE_OSX_ARCHITECTURES)
		if(NOT arch IN_LIST have)
			message(FATAL_ERROR
				"${lib}\n"
				"  is ${have} only, but this is a universal build (${CMAKE_OSX_ARCHITECTURES}).\n"
				"  Either point CMAKE_PREFIX_PATH at a universal build of openal-soft,\n"
				"  or configure a native-only build with -DCMAKE_OSX_ARCHITECTURES=${CMAKE_SYSTEM_PROCESSOR}")
		endif()
	endforeach()
endfunction()

if(APPLE AND DHEWM3_SOUND_BACKEND STREQUAL "OpenAL")
	check_universal_dependency(OpenAL::OpenAL)
endif()

# --------------------------------------------------------------------------- #
# Compiler and linker flags
# --------------------------------------------------------------------------- #

# Adds -Wno-<name>, but only if the compiler actually knows that warning.
# (Testing the negative form is useless - clang accepts unknown -Wno-* silently.)
function(disable_warning name)
	string(MAKE_C_IDENTIFIER "have_warning_${name}" have_it)
	check_cxx_compiler_flag("-W${name}" ${have_it})
	if(${have_it})
		add_compile_options("-Wno-${name}")
	endif()
endfunction()

# The same, for a warning that only exists for C++: GCC rejects those on a C
# source file with "valid for C++/ObjC++ but not for C" (clang does not mind).
function(disable_cxx_warning name)
	string(MAKE_C_IDENTIFIER "have_warning_${name}" have_it)
	check_cxx_compiler_flag("-W${name}" ${have_it})
	if(${have_it})
		add_compile_options("$<$<COMPILE_LANGUAGE:CXX,OBJCXX>:-Wno-${name}>")
	endif()
endfunction()

# Warnings that fire hundreds or thousands of times in this 2004 codebase and
# would otherwise drown out anything worth reading. For every clang and GCC,
# clang-cl included: that one takes the MSVC branch below, whose /wd list it
# ignores, but its /W3 is clang's -Wall.
function(disable_legacy_warnings)
	disable_warning(sign-compare)
	disable_warning(switch)
	disable_cxx_warning(c++20-compat)	# variables named "requires"
	disable_cxx_warning(class-memaccess)	# memcpy() on non-trivial classes (GCC's name)
	disable_warning(nontrivial-memcall)	# ... and clang's name for it
	disable_warning(deprecated-declarations)	# sprintf() etc, deprecated by recent macOS SDKs
	disable_warning(unused-but-set-variable)
	disable_warning(unused-private-field)
	disable_warning(unused-const-variable)
	disable_warning(unused-function)
	disable_warning(self-assign-field)
endfunction()

if(MSVC)
	add_compile_options(/W3)
	if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")	# clang-cl
		disable_legacy_warnings()	# after /W3, which would turn them back on
	else()
		add_compile_options(/MP)		# build with all cores (clang-cl has no /MP; Ninja runs it in parallel)
	endif()
	add_compile_options(/we4840)		# passing a class to a vararg function (probably printf-like)
	# truncating int<->pointer conversions are errors, for 64bit safety
	add_compile_options(/we4306 /we4311 /we4312 /we4302)
	add_compile_options(
		/wd4100		# unreferenced formal parameter
		/wd4127		# conditional expression is constant
		/wd4244		# possible loss of data
		/wd4245		# signed/unsigned mismatch
		/wd4267		# possible loss of data
		/wd4714		# 'function' marked as __forceinline not inlined
		/wd4996		# 'function': was declared deprecated
		/wd4068		# unknown pragma
		/wd4458		# declaration of 'variable' hides class member
	)
	# TypeInfo.cpp does "#define private public"
	add_compile_definitions(_ALLOW_KEYWORD_MACROS)

	# Doom 3's event system casts every handler to eventCallback_t, which is
	# `void (idClass::*)()`, and calls it back through that type. MSVC sizes a
	# pointer-to-member from the inheritance graph of the class it points into,
	# so idActor's and idClass's are not the same width and the cast is an
	# error rather than a warning. /vmg gives every member pointer the general
	# representation, which is the one that makes the cast mean what the code
	# has always assumed it means. (Itanium-ABI compilers - the macOS host's -
	# have one representation and never had the question.)
	add_compile_options(/vmg)

	set(CMAKE_C_FLAGS_DEBUG				"-D_DEBUG /Od /Zi /MDd")
	set(CMAKE_C_FLAGS_RELEASE			"/Ox /Oy /MD")
	set(CMAKE_C_FLAGS_RELWITHDEBINFO	"/Ox /Oy /Zi /MD")
	set(CMAKE_C_FLAGS_MINSIZEREL		"/Ox /Oy /Os /MD")

	# 8MB stack instead of 1MB, so big models don't overflow it with _alloca()
	add_link_options(/STACK:8388608)
else() # GCC / clang (incl. AppleClang and MinGW)
	add_compile_options(-pipe -Wall)

	# Doom 3's code does a lot of type punning and predates strict aliasing rules
	add_compile_options(-fno-strict-aliasing)

	# let the compiler emit CPU instructions for math functions instead of libm calls
	add_compile_options(-fno-math-errno -fno-trapping-math -ffinite-math-only)

	# don't let the compiler contract a*b+c into fma(), it changes results
	# (https://gcc.gnu.org/bugzilla/show_bug.cgi?id=100839)
	check_cxx_compiler_flag("-ffp-contract=off" cxx_has_fp_contract)
	if(cxx_has_fp_contract)
		add_compile_options(-ffp-contract=off)
	endif()

	if(NOT WIN32)
		add_compile_options(-fvisibility=hidden)
	endif()

	add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-Woverloaded-virtual>)

	disable_legacy_warnings()

	set(CMAKE_C_FLAGS_DEBUG				"-g -ggdb -D_DEBUG -O0")
	set(CMAKE_C_FLAGS_RELEASE			"-O2 -fomit-frame-pointer")
	set(CMAKE_C_FLAGS_RELWITHDEBINFO	"-g -ggdb -O2 -fno-omit-frame-pointer")
	set(CMAKE_C_FLAGS_MINSIZEREL		"-Os -fomit-frame-pointer")

	if(ASAN)
		add_compile_options(-fsanitize=address)
		add_link_options(-fsanitize=address)
	endif()
	if(UBSAN)
		add_compile_options(-fsanitize=undefined)
		add_link_options(-fsanitize=undefined)
	endif()

	if(WIN32) # MinGW
		# 8MB stack instead of 1MB, so big models don't overflow it with _alloca()
		add_link_options(-Wl,--stack,8388608)
	endif()
endif()

# Disable assertions in release builds. RelWithDebInfo deliberately keeps them,
# which is why these flags are spelled out instead of using CMake's defaults.
set(CMAKE_C_FLAGS_RELEASE			"-DNDEBUG ${CMAKE_C_FLAGS_RELEASE}")
set(CMAKE_C_FLAGS_MINSIZEREL		"-DNDEBUG ${CMAKE_C_FLAGS_MINSIZEREL}")

foreach(cfg DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
	set(CMAKE_CXX_FLAGS_${cfg} "${CMAKE_C_FLAGS_${cfg}}")
	if(APPLE)
		# keep the Objective-C(++) sources in sys/ on the same flags (esp. NDEBUG)
		set(CMAKE_OBJC_FLAGS_${cfg}   "${CMAKE_C_FLAGS_${cfg}}")
		set(CMAKE_OBJCXX_FLAGS_${cfg} "${CMAKE_C_FLAGS_${cfg}}")
	endif()
endforeach()

# --------------------------------------------------------------------------- #
# Global definitions
# --------------------------------------------------------------------------- #

if(D3_IOS)
	# MACOS_X is the engine's "Apple" switch, and everything it guards holds on
	# iOS too: the localized key names, the machine-spec question, the tty.
	set(os "ios")
	add_compile_definitions(MACOS_X=1 D3_IOS=1)
elseif(APPLE)
	set(os "macosx")
	add_compile_definitions(MACOS_X=1)
elseif(D3_LINUX)
	set(os "linux")
elseif(D3_WEB)
	set(os "web")
else()
	set(os "windows")
	# Windows 10 and up. Doom 3 asked for 0x0501 (XP) and upstream dhewm3 kept
	# it; eacp is a D3D12 library and compiles against a far newer SDK than that
	# in the same translation units, so the two have to agree on the higher one.
	add_compile_definitions(
		WINVER=0x0A00
		_WIN32_WINNT=0x0A00
		WIN32_LEAN_AND_MEAN
		NOMINMAX
	)
endif()

# D3_OSTYPE ends up in savegames, D3_ARCH and D3_SIZEOFPTR are set in sys/platform.h
# from the compiler's own predefines (they differ per slice of a universal binary,
# so the buildsystem can't know them).
add_compile_definitions(D3_OSTYPE="${os}")
# Both supported platforms are little endian on every architecture they run on.
add_compile_definitions(D3_IS_BIG_ENDIAN=0)

if(REPRODUCIBLE_BUILD)
	add_compile_definitions(ID_REPRODUCIBLE_BUILD)
endif()

if(CURL_FOUND)
	set(ID_ENABLE_CURL ON)
endif()

configure_file(
	"${CMAKE_CURRENT_SOURCE_DIR}/config.h.in"
	"${CMAKE_CURRENT_BINARY_DIR}/config.h"
)

include_directories("${CMAKE_CURRENT_BINARY_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}")

# --------------------------------------------------------------------------- #
# Source lists
# --------------------------------------------------------------------------- #

# Optimize a source file even in debug builds, to keep loading times bearable.
# Used for the bundled libraries (stb_*, miniz) that we don't debug anyway.
function(always_optimize_sourcefile srcfilename)
	if(MSVC)
		set_source_files_properties(${srcfilename} PROPERTIES COMPILE_OPTIONS "/Ox")
	else()
		set_source_files_properties(${srcfilename} PROPERTIES COMPILE_OPTIONS "-O2")
	endif()
endfunction()

# Headers are globbed in and added to the targets purely so they show up in IDEs.
function(add_globbed_headers SRCLIST PATHPREFIX)
	file(GLOB_RECURSE tmp_hdrs RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" "${PATHPREFIX}/*.h")
	set(${SRCLIST} ${tmp_hdrs} ${${SRCLIST}} PARENT_SCOPE)
endfunction()

set(src_renderer
	renderer/Cinematic.cpp
	renderer/GuiModel.cpp
	renderer/Image_files.cpp
	renderer/Image_init.cpp
	renderer/Image_load.cpp
	renderer/Image_process.cpp
	renderer/Image_program.cpp
	renderer/Interaction.cpp
	renderer/Material.cpp
	renderer/MegaTexture.cpp
	renderer/Model.cpp
	renderer/ModelDecal.cpp
	renderer/ModelManager.cpp
	renderer/ModelOverlay.cpp
	renderer/Model_beam.cpp
	renderer/Model_ase.cpp
	renderer/Model_liquid.cpp
	renderer/Model_lwo.cpp
	renderer/Model_ma.cpp
	renderer/Model_md3.cpp
	renderer/Model_md5.cpp
	renderer/Model_prt.cpp
	renderer/Model_sprite.cpp
	renderer/RenderEntity.cpp
	renderer/RenderSystem.cpp
	renderer/RenderSystem_init.cpp
	renderer/RenderWorld.cpp
	renderer/RenderWorld_demo.cpp
	renderer/RenderWorld_load.cpp
	renderer/RenderWorld_portals.cpp
	renderer/VertexCache.cpp
	renderer/tr_backend.cpp
	renderer/tr_deform.cpp
	renderer/tr_font.cpp
	renderer/tr_guisurf.cpp
	renderer/tr_light.cpp
	renderer/tr_lightrun.cpp
	renderer/tr_main.cpp
	renderer/tr_orderIndexes.cpp
	renderer/tr_polytope.cpp
	renderer/tr_render.cpp
	renderer/tr_rendertools.cpp
	renderer/tr_shadowbounds.cpp
	renderer/tr_stencilshadow.cpp
	renderer/tr_subview.cpp
	renderer/tr_trace.cpp
	renderer/tr_trisurf.cpp
	renderer/tr_turboshadow.cpp

	renderer/stblib_impls.c
)

always_optimize_sourcefile(renderer/stblib_impls.c)

# eacp's Linux image codec carries stb_image and stb_image_write with external
# linkage, so on Linux the engine uses those instead of compiling its own (the
# comment at the top of stblib_impls.c says why that is safe). The web build
# uses the same codec.
if(D3_LINUX OR D3_WEB)
	set_source_files_properties(renderer/stblib_impls.c PROPERTIES COMPILE_DEFINITIONS D3_STB_FROM_EACP)
endif()

add_globbed_headers(src_renderer "renderer")

set(src_framework
	framework/CVarSystem.cpp
	framework/CmdSystem.cpp
	framework/Common.cpp
	framework/Compressor.cpp
	framework/Console.cpp
	framework/DemoFile.cpp
	framework/DeclAF.cpp
	framework/DeclEntityDef.cpp
	framework/DeclFX.cpp
	framework/DeclManager.cpp
	framework/DeclParticle.cpp
	framework/DeclPDA.cpp
	framework/DeclSkin.cpp
	framework/DeclTable.cpp
	framework/Dhewm3SettingsMenu.cpp
	framework/EditField.cpp
	framework/EventLoop.cpp
	framework/File.cpp
	framework/FileSystem.cpp
	framework/KeyInput.cpp
	framework/QuickStart.cpp
	framework/UsercmdGen.cpp
	framework/Session_menu.cpp
	framework/Session.cpp
	framework/async/AsyncClient.cpp
	framework/async/AsyncNetwork.cpp
	framework/async/AsyncServer.cpp
	framework/async/MsgChannel.cpp
	framework/async/NetworkSystem.cpp
	framework/async/ServerScan.cpp
	framework/minizip/ioapi.c
	framework/minizip/unzip.cpp
)

always_optimize_sourcefile(framework/minizip/ioapi.c)
always_optimize_sourcefile(framework/minizip/unzip.cpp)

add_globbed_headers(src_framework "framework")

set(src_cm
	cm/CollisionModel_contacts.cpp
	cm/CollisionModel_contents.cpp
	cm/CollisionModel_debug.cpp
	cm/CollisionModel_files.cpp
	cm/CollisionModel_load.cpp
	cm/CollisionModel_rotate.cpp
	cm/CollisionModel_trace.cpp
	cm/CollisionModel_translate.cpp
)

add_globbed_headers(src_cm "cm")

set(src_dmap
	tools/compilers/dmap/dmap.cpp
	tools/compilers/dmap/facebsp.cpp
	tools/compilers/dmap/glfile.cpp
	tools/compilers/dmap/leakfile.cpp
	tools/compilers/dmap/map.cpp
	tools/compilers/dmap/optimize.cpp
	tools/compilers/dmap/output.cpp
	tools/compilers/dmap/portals.cpp
	tools/compilers/dmap/shadowopt3.cpp
	tools/compilers/dmap/tritjunction.cpp
	tools/compilers/dmap/tritools.cpp
	tools/compilers/dmap/ubrush.cpp
	tools/compilers/dmap/usurface.cpp
)

add_globbed_headers(src_dmap "tools/compilers/dmap")

set(src_aas
	tools/compilers/aas/AASBuild.cpp
	tools/compilers/aas/AASBuild_file.cpp
	tools/compilers/aas/AASBuild_gravity.cpp
	tools/compilers/aas/AASBuild_ledge.cpp
	tools/compilers/aas/AASBuild_merge.cpp
	tools/compilers/aas/AASCluster.cpp
	tools/compilers/aas/AASFile.cpp
	tools/compilers/aas/AASFile_optimize.cpp
	tools/compilers/aas/AASFile_sample.cpp
	tools/compilers/aas/AASReach.cpp
	tools/compilers/aas/AASFileManager.cpp
	tools/compilers/aas/Brush.cpp
	tools/compilers/aas/BrushBSP.cpp
)

add_globbed_headers(src_aas "tools/compilers/aas")

set(src_roq
	tools/compilers/roqvq/NSBitmapImageRep.cpp
	tools/compilers/roqvq/codec.cpp
	tools/compilers/roqvq/roq.cpp
	tools/compilers/roqvq/roqParam.cpp
)

add_globbed_headers(src_roq "tools/compilers/roqvq")

set(src_snd
	sound/snd_cache.cpp
	sound/snd_decoder.cpp
	sound/snd_efxfile.cpp
	sound/snd_emitter.cpp
	sound/snd_reverb.cpp
	sound/snd_shader.cpp
	sound/snd_system.cpp
	sound/snd_wavefile.cpp
	sound/snd_world.cpp

	sound/stbvorbis_impl.c
)

# The MakeASound backend: Doom 3's software mixer (snd_mixer.cpp) and the
# output that hands its blocks to MakeASound (snd_makeasound.cpp, the only file
# that includes it). D3_SOUND_SOFTWARE_MIXER, set on the dhewm3 target below,
# compiles the OpenAL code out of the rest.
if(DHEWM3_SOUND_BACKEND STREQUAL "MakeASound")
	list(APPEND src_snd
		sound/snd_mixer.cpp
		sound/snd_makeasound.cpp
	)
	# mixing every channel runs on every tic; keep it fast in debug builds too
	always_optimize_sourcefile(sound/snd_mixer.cpp)
endif()

always_optimize_sourcefile(sound/stbvorbis_impl.c)
# The reverb runs per sample in the mixer; keep it fast in debug builds too.
always_optimize_sourcefile(sound/snd_reverb.cpp)

add_globbed_headers(src_snd "sound")

set(src_ui
	ui/BindWindow.cpp
	ui/ChoiceWindow.cpp
	ui/DeviceContext.cpp
	ui/EditWindow.cpp
	ui/FieldWindow.cpp
	ui/GameBearShootWindow.cpp
	ui/GameBustOutWindow.cpp
	ui/GameSSDWindow.cpp
	ui/GuiScript.cpp
	ui/ListGUI.cpp
	ui/ListWindow.cpp
	ui/MarkerWindow.cpp
	ui/RegExp.cpp
	ui/RenderWindow.cpp
	ui/SimpleWindow.cpp
	ui/SliderWindow.cpp
	ui/UserInterface.cpp
	ui/Window.cpp
	ui/Winvar.cpp
)

add_globbed_headers(src_ui "ui")

set(src_idlib
	idlib/bv/Bounds.cpp
	idlib/bv/Frustum.cpp
	idlib/bv/Sphere.cpp
	idlib/bv/Box.cpp
	idlib/geometry/DrawVert.cpp
	idlib/geometry/Winding2D.cpp
	idlib/geometry/Surface_SweptSpline.cpp
	idlib/geometry/Winding.cpp
	idlib/geometry/Surface.cpp
	idlib/geometry/Surface_Patch.cpp
	idlib/geometry/TraceModel.cpp
	idlib/geometry/JointTransform.cpp
	idlib/hashing/CRC32.cpp
	idlib/hashing/MD4.cpp
	idlib/hashing/MD5.cpp
	idlib/math/Angles.cpp
	idlib/math/Lcp.cpp
	idlib/math/Math.cpp
	idlib/math/Matrix.cpp
	idlib/math/Ode.cpp
	idlib/math/Plane.cpp
	idlib/math/Pluecker.cpp
	idlib/math/Polynomial.cpp
	idlib/math/Quat.cpp
	idlib/math/Rotation.cpp
	idlib/math/Simd.cpp
	idlib/math/Simd_Generic.cpp
	idlib/math/Simd_AltiVec.cpp
	idlib/math/Simd_MMX.cpp
	idlib/math/Simd_3DNow.cpp
	idlib/math/Simd_SSE.cpp
	idlib/math/Simd_SSE2.cpp
	idlib/math/Simd_SSE3.cpp
	idlib/math/Vector.cpp
	idlib/BitMsg.cpp
	idlib/LangDict.cpp
	idlib/Lexer.cpp
	idlib/Lib.cpp
	idlib/containers/HashIndex.cpp
	idlib/Dict.cpp
	idlib/Str.cpp
	idlib/Parser.cpp
	idlib/MapFile.cpp
	idlib/CmdArgs.cpp
	idlib/Token.cpp
	idlib/Base64.cpp
	idlib/Timer.cpp
	idlib/Heap.cpp
)

add_globbed_headers(src_idlib "idlib")

# The settings menu, and only the part of it that is dhewm3's own.
#
# Dear ImGui itself is no longer compiled here. Its sources are still the ones in
# libs/imgui - ../CMake/FindImGui.cmake builds them, and says at length why there
# has to be exactly one copy of them in the binary - but the target they are
# built into is imgui-eacp's dependency as much as this one's, so it is declared
# at the repository root where both can see it. This target links imgui::imgui,
# which brings the headers with it.
#
# The two backends that went in step 5 are back, and neither is here: the
# platform one is sys/eacp/ImGuiBackend.cpp and the renderer one is imgui-eacp's
# Gui::DrawRenderer, reached through idRenderBackend::DrawImGui.
set(src_imgui
	sys/sys_imgui.h
	sys/sys_imgui.cpp
	sys/imgui_savestyle.cpp
)


set(src_game
	game/AF.cpp
	game/AFEntity.cpp
	game/Actor.cpp
	game/Camera.cpp
	game/Entity.cpp
	game/BrittleFracture.cpp
	game/Fx.cpp
	game/GameEdit.cpp
	game/Game_local.cpp
	game/Game_network.cpp
	game/Item.cpp
	game/IK.cpp
	game/Light.cpp
	game/Misc.cpp
	game/Mover.cpp
	game/Moveable.cpp
	game/MultiplayerGame.cpp
	game/Player.cpp
	game/PlayerIcon.cpp
	game/PlayerView.cpp
	game/Projectile.cpp
	game/Pvs.cpp
	game/SecurityCamera.cpp
	game/SmokeParticles.cpp
	game/Sound.cpp
	game/Target.cpp
	game/Trigger.cpp
	game/Weapon.cpp
	game/WorldSpawn.cpp
	game/ai/AAS.cpp
	game/ai/AAS_debug.cpp
	game/ai/AAS_pathing.cpp
	game/ai/AAS_routing.cpp
	game/ai/AI.cpp
	game/ai/AI_events.cpp
	game/ai/AI_pathing.cpp
	game/ai/AI_Vagary.cpp
	game/gamesys/DebugGraph.cpp
	game/gamesys/Class.cpp
	game/gamesys/Event.cpp
	game/gamesys/SaveGame.cpp
	game/gamesys/SysCmds.cpp
	game/gamesys/SysCvar.cpp
	game/gamesys/TypeInfo.cpp
	game/anim/Anim.cpp
	game/anim/Anim_Blend.cpp
	game/anim/Anim_Import.cpp
	game/anim/Anim_Testmodel.cpp
	game/script/Script_Compiler.cpp
	game/script/Script_Interpreter.cpp
	game/script/Script_Program.cpp
	game/script/Script_Thread.cpp
	game/physics/Clip.cpp
	game/physics/Force.cpp
	game/physics/Force_Constant.cpp
	game/physics/Force_Drag.cpp
	game/physics/Force_Field.cpp
	game/physics/Force_Spring.cpp
	game/physics/Physics.cpp
	game/physics/Physics_AF.cpp
	game/physics/Physics_Actor.cpp
	game/physics/Physics_Base.cpp
	game/physics/Physics_Monster.cpp
	game/physics/Physics_Parametric.cpp
	game/physics/Physics_Player.cpp
	game/physics/Physics_RigidBody.cpp
	game/physics/Physics_Static.cpp
	game/physics/Physics_StaticMulti.cpp
	game/physics/Push.cpp
)

add_globbed_headers(src_game "game")

set(src_d3xp
	d3xp/AF.cpp
	d3xp/AFEntity.cpp
	d3xp/Actor.cpp
	d3xp/Camera.cpp
	d3xp/Entity.cpp
	d3xp/BrittleFracture.cpp
	d3xp/Fx.cpp
	d3xp/GameEdit.cpp
	d3xp/Game_local.cpp
	d3xp/Game_network.cpp
	d3xp/Item.cpp
	d3xp/IK.cpp
	d3xp/Light.cpp
	d3xp/Misc.cpp
	d3xp/Mover.cpp
	d3xp/Moveable.cpp
	d3xp/MultiplayerGame.cpp
	d3xp/Player.cpp
	d3xp/PlayerIcon.cpp
	d3xp/PlayerView.cpp
	d3xp/Projectile.cpp
	d3xp/Pvs.cpp
	d3xp/SecurityCamera.cpp
	d3xp/SmokeParticles.cpp
	d3xp/Sound.cpp
	d3xp/Target.cpp
	d3xp/Trigger.cpp
	d3xp/Weapon.cpp
	d3xp/WorldSpawn.cpp
	d3xp/ai/AAS.cpp
	d3xp/ai/AAS_debug.cpp
	d3xp/ai/AAS_pathing.cpp
	d3xp/ai/AAS_routing.cpp
	d3xp/ai/AI.cpp
	d3xp/ai/AI_events.cpp
	d3xp/ai/AI_pathing.cpp
	d3xp/ai/AI_Vagary.cpp
	d3xp/gamesys/DebugGraph.cpp
	d3xp/gamesys/Class.cpp
	d3xp/gamesys/Event.cpp
	d3xp/gamesys/SaveGame.cpp
	d3xp/gamesys/SysCmds.cpp
	d3xp/gamesys/SysCvar.cpp
	d3xp/gamesys/TypeInfo.cpp
	d3xp/anim/Anim.cpp
	d3xp/anim/Anim_Blend.cpp
	d3xp/anim/Anim_Import.cpp
	d3xp/anim/Anim_Testmodel.cpp
	d3xp/script/Script_Compiler.cpp
	d3xp/script/Script_Interpreter.cpp
	d3xp/script/Script_Program.cpp
	d3xp/script/Script_Thread.cpp
	d3xp/physics/Clip.cpp
	d3xp/physics/Force.cpp
	d3xp/physics/Force_Constant.cpp
	d3xp/physics/Force_Drag.cpp
	d3xp/physics/Force_Field.cpp
	d3xp/physics/Force_Spring.cpp
	d3xp/physics/Physics.cpp
	d3xp/physics/Physics_AF.cpp
	d3xp/physics/Physics_Actor.cpp
	d3xp/physics/Physics_Base.cpp
	d3xp/physics/Physics_Monster.cpp
	d3xp/physics/Physics_Parametric.cpp
	d3xp/physics/Physics_Player.cpp
	d3xp/physics/Physics_RigidBody.cpp
	d3xp/physics/Physics_Static.cpp
	d3xp/physics/Physics_StaticMulti.cpp
	d3xp/physics/Push.cpp
	d3xp/Grabber.cpp
	d3xp/physics/Force_Grab.cpp
)

add_globbed_headers(src_d3xp "d3xp")

set(src_debuggerServer
	tools/debugger/DebuggerBreakpoint.h
	tools/debugger/DebuggerBreakpoint.cpp
	tools/debugger/DebuggerServer.h
	tools/debugger/DebuggerServer.cpp
	tools/debugger/DebuggerScript.h
	tools/debugger/DebuggerScript.cpp
	tools/debugger/DebuggerMessages.h
	tools/debugger/debugger.cpp

	tools/edit_stub.cpp
	tools/edit_public.h
	tools/debugger/debugger_common.h
)

set(src_core
	${src_renderer}
	${src_framework}
	${src_cm}
	${src_dmap}
	${src_aas}
	${src_roq}
	${src_snd}
	${src_ui}
	${src_debuggerServer}
	${src_imgui}
)

# The backend the renderer is built on. It was one of two until step 5: the
# SDL/GL executable had a GL context and no eacp device, and this one has the
# reverse, so the linker decided per target. There is one target now.
set(src_renderbackend
	renderer/RenderBackend_Eacp.h
	renderer/RenderBackend_Eacp.cpp
	renderer/RenderProgs_Eacp.h
	renderer/RenderProgs_Eacp.cpp)

# The eacp host: the window, the view that drives the frame, the input layer and
# the ImGui platform backend, and the Sys_ layer every host shares on top of
# eacp (Sys.cpp). Every file here is portable C++.
set(src_sys
	sys/eacp/App.h
	sys/eacp/Main.cpp
	sys/eacp/View.h
	sys/eacp/View.cpp
	sys/eacp/DemoData.h
	sys/eacp/DemoData.cpp
	sys/eacp/GameData.h
	sys/eacp/GameData.cpp
	sys/eacp/Platform.h
	sys/eacp/Sys.cpp
	sys/eacp/GLimp.cpp
	sys/eacp/Input.h
	sys/eacp/Input.cpp
	sys/eacp/ImGuiBackend.h
	sys/eacp/ImGuiBackend.cpp
	sys/eacp/Touch.h

	# Window-system-free, and shared by every host: the threading is on eacp's
	# threads and the CPU feature detection on the compiler's own intrinsics.
	sys/cpu.cpp
	sys/threads.cpp
	sys/sys_local.cpp

	sys/platform.h
	sys/sys_local.h
	sys/sys_public.h
)

# And what is per-host under it: what eacp has no word for - the clock, the
# crash handlers, the console, the memory size - and the sockets.
if(D3_IOS)
	list(APPEND src_sys
		sys/eacp/Platform-Apple.mm
		sys/ios/IOSHost.h
		sys/ios/Lifecycle.mm
		sys/ios/TouchOverlay.mm
		sys/posix/posix_net.cpp
		sys/posix/posix_main.cpp
	)
	# The overlay and the lifecycle keep UIKit objects in globals and ivars,
	# which wants ARC; the rest of the tree's Objective-C++ is manual.
	set_source_files_properties(sys/ios/Lifecycle.mm sys/ios/TouchOverlay.mm
		PROPERTIES COMPILE_OPTIONS -fobjc-arc)
elseif(APPLE)
	list(APPEND src_sys
		sys/eacp/Platform-Apple.mm
		sys/posix/posix_net.cpp
		sys/posix/posix_main.cpp
	)
elseif(D3_LINUX)
	list(APPEND src_sys
		sys/posix/posix_net.cpp
		sys/posix/posix_main.cpp
	)
elseif(D3_WEB)
	# A page opens no socket of its own, so the network layer is a stub that
	# reports no network rather than posix_net.cpp.
	list(APPEND src_sys
		sys/web/web_main.cpp
		sys/web/web_net.cpp
		sys/posix/posix_main.cpp
	)
else()
	list(APPEND src_sys
		sys/win32/win_local.h
		sys/win32/win_main.cpp
		sys/win32/win_shared.cpp
		sys/win32/win_net.cpp
	)
endif()

# --------------------------------------------------------------------------- #
# Targets
# --------------------------------------------------------------------------- #

add_library(idlib STATIC ${src_idlib})
set_target_properties(idlib PROPERTIES POSITION_INDEPENDENT_CODE ON)
source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} PREFIX neo FILES ${src_idlib})

# Offline comparison of idReverb (sound/snd_reverb.cpp, the software EAX reverb)
# against OpenAL Soft's EAX reverb on a loopback device: renders impulse
# responses of a set of presets through both and prints decay times, levels and
# stereo width side by side. snd_reverb.cpp has no engine dependencies, so the
# tool is just the two files and OpenAL - found above for this target alone when
# the game itself uses the MakeASound backend.
if(DHEWM3_BUILD_REVERB_TEST)
	add_executable(reverbtest sound/snd_reverb_test.cpp sound/snd_reverb.cpp)
	target_link_libraries(reverbtest PRIVATE OpenAL::OpenAL)
	set_target_properties(reverbtest PROPERTIES CXX_STANDARD 20)
endif()

# The hardlinked game is an object library rather than more sources of dhewm3:
# the executable is C++20 (below) and the game code is not - it has variables
# named `requires` - so it keeps the directory's C++11, as the game libraries
# do. Objects rather than a static library, because most of the game's classes
# are reached only through the static constructors that register them by name,
# which an archive member nothing references would lose.
if(HARDLINK_GAME)
	if(BASE)
		if(D3XP)
			message(WARNING "HARDLINK_GAME can only link one game - building base, not d3xp (disable BASE for a d3xp build)")
		endif()
		add_library(hardlinked_game OBJECT ${src_game})
		set(hardlinked_game_dir "game")
	elseif(D3XP)
		add_library(hardlinked_game OBJECT ${src_d3xp})
		target_compile_definitions(hardlinked_game PRIVATE _D3XP CTF)
		set(hardlinked_game_dir "d3xp")
	endif()
	if(TARGET hardlinked_game)
		target_include_directories(hardlinked_game PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/${hardlinked_game_dir}")
		target_link_libraries(hardlinked_game PRIVATE idlib)
	endif()
endif()

# There were two executables here for the whole of Phase 2 - the SDL/GL one the
# regression gate measured, and the eacp one growing until it matched. Step 5
# deleted the first the day the second passed that gate (`git show
# b2212f9:plan.md`, Phase 2 step 5), and this is what is left.
if(CORE)
	# MACOSX_BUNDLE is the macOS half of what eacp_set_gui_subsystem() does for
	# Windows below: an app that owns a window rather than a console.
	if(APPLE)
		set(exe_kind MACOSX_BUNDLE)
	else()
		set(exe_kind "")
	endif()

	add_executable(dhewm3 ${exe_kind} ${src_core} ${src_sys} ${src_renderbackend})
	source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} PREFIX neo FILES ${src_core} ${src_sys} ${src_renderbackend})

	target_include_directories(dhewm3 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/libs/imgui")
	# eacp is the platform layer and OpenAL is the sound one. SDL was here for
	# the whole of Phase 1 and most of Phase 2; step 5 took its last four
	# reasons - qgl.h's GL types, idlib's endian macros, the script debugger's
	# mutexes, and the odds and ends in cpu.cpp, posix_main.cpp and Common.cpp -
	# and this line is the proof: a surviving reference would not link.
	# imgui-eacp brings imgui::imgui and eacp-sprites with it, which is where
	# <imgui.h> and the whole GPU stack come from on this target. eacp-network
	# and eacp-text are the first run on a machine with no game data: the demo
	# is fetched with OnlineResource, behind a progress screen drawn with the
	# sprite and glyph batchers (sys/eacp/DemoData.cpp).
	#
	# miniz is eacp's too. The engine used to compile a copy of its own, for
	# minizip's inflate and stb_image_write's deflate, and eacp-core carries
	# another for its Zip module - which OnlineResource reaches, so the two
	# would each define the whole zlib API in one executable. One copy it is.
	target_link_libraries(dhewm3 PRIVATE idlib eacp-gpu eacp-sprites eacp-text eacp-network miniz imgui-eacp)

	# the sound backend (DHEWM3_SOUND_BACKEND, top-level CMakeLists.txt)
	if(DHEWM3_SOUND_BACKEND STREQUAL "MakeASound")
		target_link_libraries(dhewm3 PRIVATE MakeASound)
		target_compile_definitions(dhewm3 PRIVATE D3_SOUND_SOFTWARE_MIXER)
	else()
		target_link_libraries(dhewm3 PRIVATE OpenAL::OpenAL)
	endif()

	if(APPLE)
		if(D3_IOS)
			target_link_libraries(dhewm3 PRIVATE "-framework UIKit" "-framework Foundation")
		else()
			target_link_libraries(dhewm3 PRIVATE "-framework Cocoa")
		endif()

		# CMake repeats a static library on the link line whenever a later
		# entry depends on it, because GNU ld resolves archives in one pass and
		# needs the repeat. Apple's linker does not, and since Xcode 15 it says
		# so once per repeat: eacp-gpu (named here and reached again through
		# imgui-eacp) and ResEmbed (reached through both eacp-core and Miro)
		# each earn a line. The repeats are correct and belong to the
		# dependency graph rather than to this file; this turns off the
		# complaint about them.
		check_linker_flag(CXX "LINKER:-no_warn_duplicate_libraries" HAVE_NO_WARN_DUPLICATE_LIBRARIES)
		if(HAVE_NO_WARN_DUPLICATE_LIBRARIES)
			target_link_options(dhewm3 PRIVATE "LINKER:-no_warn_duplicate_libraries")
		endif()
	elseif(D3_LINUX)
		# The threads sys/threads.cpp starts. (dlopen for the game libraries is
		# eacp's now, and eacp-core links what it needs for it.)
		find_package(Threads REQUIRED)
		target_link_libraries(dhewm3 PRIVATE Threads::Threads)
	elseif(D3_WEB)
		# eacp's link options for a page (a growable memory, a runtime that
		# exits with Apps::quit, the uncaught-exception hook) and its page,
		# dhewm3.html, beside the .js and the .wasm (eacp's Docs/Web.md).
		eacp_web_executable(dhewm3 NO_GALLERY DESCRIPTION "Doom 3, in the browser")

		# After eacp's, so these win where they overlap (its stack is 1 MB).
		# Doom 3 puts whole vertex arrays on the stack with alloca(), and the
		# desktop builds give it 8 MB for that reason; wasm32 can address 4 GB,
		# which a level plus the 460 MB demo pk4 in the in-memory file system
		# needs a good part of.
		target_link_options(dhewm3 PRIVATE
			-sSTACK_SIZE=8MB
			-sINITIAL_MEMORY=256MB
			-sMAXIMUM_MEMORY=4GB
			"SHELL:--js-library \"${CMAKE_CURRENT_SOURCE_DIR}/sys/web/DemoFetch.js\"")
		set_property(TARGET dhewm3 APPEND PROPERTY
			LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/sys/web/DemoFetch.js")

		# What the page keeps between visits (sys/web/Storage.js): the config
		# and savegames in an IDBFS mount, the demo pk4 in IndexedDB.
		target_link_options(dhewm3 PRIVATE
			-lidbfs.js
			"SHELL:--js-library \"${CMAKE_CURRENT_SOURCE_DIR}/sys/web/Storage.js\"")
		set_property(TARGET dhewm3 APPEND PROPERTY
			LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/sys/web/Storage.js")

		# Where the page streams the demo installer from. Its own host sends no
		# CORS headers, so this is a relay that does: tools/web-proxy/ is a
		# Cloudflare Worker for exactly that file. The page can override it at
		# run time (?demoUrl=... or Module.dhewm3DemoUrl, sys/web/DemoFetch.js).
		set(DHEWM3_WEB_DEMO_URL "https://dhewm3-demo-proxy.eyalamirmusic.workers.dev/" CACHE STRING
			"The URL the web build fetches the Doom 3 demo installer from (a CORS relay, see tools/web-proxy)")
		set_property(SOURCE sys/eacp/DemoData.cpp APPEND PROPERTY
			COMPILE_DEFINITIONS "DHEWM3_WEB_DEMO_URL=\"${DHEWM3_WEB_DEMO_URL}\"")

		# The site: <build>/site holds exactly what a static host serves -
		# index.html (ours, sys/web/index.html: the click to play, the loading
		# bar, the WebGPU check; eacp's generic dhewm3.html stays behind in the
		# build tree), touch.js (the on-screen controls index.html loads on
		# phones and tablets), GameData.js (the choice between the demo and
		# the player's own Doom 3, made before the engine runs), dhewm3.js and
		# dhewm3.wasm.
		# .github/workflows/pages.yml deploys that folder.
		set(web_site_dir "${CMAKE_BINARY_DIR}/site")
		add_custom_command(TARGET dhewm3 POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E make_directory "${web_site_dir}"
			COMMAND ${CMAKE_COMMAND} -E copy_if_different
				"${CMAKE_CURRENT_SOURCE_DIR}/sys/web/index.html"
				"${CMAKE_CURRENT_SOURCE_DIR}/sys/web/touch.js"
				"${CMAKE_CURRENT_SOURCE_DIR}/sys/web/GameData.js"
				"$<TARGET_FILE:dhewm3>"
				"$<TARGET_FILE_DIR:dhewm3>/$<TARGET_FILE_BASE_NAME:dhewm3>.wasm"
				"${web_site_dir}"
			VERBATIM)
		set_property(TARGET dhewm3 APPEND PROPERTY
			LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/sys/web/index.html")
		set_property(TARGET dhewm3 APPEND PROPERTY
			LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/sys/web/touch.js")
		set_property(TARGET dhewm3 APPEND PROPERTY
			LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/sys/web/GameData.js")
	else()
		# What sys/win32/ needs and eacp does not already bring: the sockets and
		# the adapter table for win_net.cpp, Sys_Init's CoInitialize,
		# timeBeginPeriod, and the symbol lookup the crash handler walks a stack
		# with.
		target_link_libraries(dhewm3 PRIVATE ws2_32 iphlpapi ole32 winmm dbghelp)
	endif()

	if(CURL_FOUND)
		target_link_libraries(dhewm3 PRIVATE CURL::libcurl)
	endif()

	# Whether a Doom 3 the player points the app at may be started as
	# Resurrection of Evil (sys/eacp/GameData.cpp): only with the d3xp game
	# library built beside the executable.
	if(D3XP AND NOT HARDLINK_GAME)
		set_property(SOURCE sys/eacp/GameData.cpp APPEND PROPERTY
			COMPILE_DEFINITIONS DHEWM3_HAS_D3XP)
	endif()

	# D3_EACP used to mark the shared engine sources that still had a platform
	# choice in them. There is only one platform layer now, so there is nothing
	# left to choose and step 5 deleted the last two blocks it guarded.
	if(HARDLINK_GAME)
		target_include_directories(dhewm3 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/${hardlinked_game_dir}")
		target_link_libraries(dhewm3 PRIVATE hardlinked_game)
	else()
		target_compile_definitions(dhewm3 PRIVATE __DOOM_DLL__)
	endif()

	# eacp is C++20; the directory this target is declared in is C++11, for the
	# Doom 3 code around it. That this target can raise the standard on its own
	# was measured before it was relied on: of the 359 translation units this
	# tree builds, every one outside neo/game and neo/d3xp already compiles
	# clean as C++20 - which is what let ${src_core} move in here. The game code
	# does not, but it is a separate shared library that stays at 11; what stops
	# it there is a parameter named `requires` in three of its headers, and
	# nothing else.
	set_target_properties(dhewm3 PROPERTIES CXX_STANDARD 20)

	# -ffinite-math-only (set for the whole tree above) is a promise that no
	# value is ever inf or NaN. The files that talk to eacp cannot make it:
	# eacp's maths headers pass infinity around on purpose (Mat4's infinite far
	# plane is a default argument), which clang reports as undefined behaviour
	# under that flag. These files do no hot maths of their own, so they give
	# the promise back rather than compile eacp's inline code under it.
	if(NOT MSVC)
		set(eacp_host_sources ${src_sys} ${src_renderbackend})
		list(FILTER eacp_host_sources INCLUDE REGEX "^sys/|_Eacp\\.")
		list(FILTER eacp_host_sources INCLUDE REGEX "\\.(cpp|mm)$")
		set_property(SOURCE ${eacp_host_sources} APPEND PROPERTY COMPILE_OPTIONS -fno-finite-math-only)
		# MakeASound's headers are eacp's too
		if(DHEWM3_SOUND_BACKEND STREQUAL "MakeASound")
			set_property(SOURCE sound/snd_makeasound.cpp APPEND PROPERTY COMPILE_OPTIONS -fno-finite-math-only)
		endif()
	endif()

	if(APPLE)
		set(bundle_id "org.dhewm3.Dhewm3")
		set_target_properties(dhewm3 PROPERTIES
			MACOSX_BUNDLE_BUNDLE_NAME "dhewm3"
			MACOSX_BUNDLE_GUI_IDENTIFIER ${bundle_id}
			XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER ${bundle_id})
	endif()

	# eacp's own: a GUI (non-console) subsystem and the embedded AppInfo the
	# library reads its name and version out of.
	eacp_set_gui_subsystem(dhewm3)

	# The icon Finder and Explorer show for the app before it runs: Doom 3's
	# own, from the original Mac (.icns) and Windows (.ico) releases.
	eacp_set_app_icon(dhewm3
		ICNS "${CMAKE_CURRENT_SOURCE_DIR}/sys/res/dhewm3.icns"
		ICO "${CMAKE_CURRENT_SOURCE_DIR}/sys/res/dhewm3.ico")

	# What set_default_target_setting(dhewm3) would do, minus the two parts of it
	# that are eacp's policy for eacp's own code rather than anything this target
	# wants. It adds -Wall -Wextra -Wpedantic, which is right for a 2026 library
	# and produces 37 warnings from one Doom 3 translation unit, across some 350
	# of them - enough to bury anything worth reading. It also turns on LTO for
	# Release, which the SDL/GL target did not have, and a port measured
	# frame-for-frame against a baseline taken without it should not quietly
	# differ in how it is optimized. The plist is the part we came for, and
	# CMake/Eacp.cmake is what fills EACP_MACOS_PLIST in.
	if(D3_IOS)
		# eacp's iOS template (its scene delegate is what Apps::run starts the
		# app from), plus: a landscape-only, full-screen game with no status
		# bar, and Documents - PATH_BASE, sys/eacp/Sys.cpp - shared through
		# the Files app and Finder, which is how game data gets onto a device.
		eacp_plist_array(dhewm3_orientations
			UIInterfaceOrientationLandscapeLeft
			UIInterfaceOrientationLandscapeRight)
		eacp_append_plist_xml(dhewm3
			"\t<key>UISupportedInterfaceOrientations</key>\n\t${dhewm3_orientations}\n")
		eacp_add_plist_entries(dhewm3
			UIRequiresFullScreen TRUE
			UIStatusBarHidden TRUE
			UIFileSharingEnabled TRUE
			LSSupportsOpeningDocumentsInPlace TRUE
			CFBundleDisplayName "dhewm3")
		set_target_properties(dhewm3 PROPERTIES
			XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2"
			MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
			MACOSX_BUNDLE_BUNDLE_VERSION "1")
	elseif(APPLE)
		set_target_properties(dhewm3 PROPERTIES
			MACOSX_BUNDLE_INFO_PLIST "${EACP_MACOS_PLIST}")
	endif()

	# openal-soft is fetched and built on Windows (../CMake/OpenALSoft.cmake), so
	# its DLL is somewhere under _deps rather than on the loader's search path.
	# Put it next to the executable, which is also where the game libraries land.
	if(WIN32 AND TARGET OpenAL AND DHEWM3_SOUND_BACKEND STREQUAL "OpenAL")
		add_custom_command(TARGET dhewm3 POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E copy_if_different
				"$<TARGET_FILE:OpenAL>" "$<TARGET_FILE_DIR:dhewm3>"
			VERBATIM)
	endif()
endif()

# The game code is built as a shared library that the executable loads at runtime,
# unless HARDLINK_GAME is set, in which case it's already part of the executable.
function(add_game_library name sourcedir)
	add_library(${name} SHARED ${ARGN})
	source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} PREFIX neo FILES ${ARGN})
	target_link_libraries(${name} PRIVATE idlib)
	target_include_directories(${name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/${sourcedir}")
	target_compile_definitions(${name} PRIVATE GAME_DLL)
	# PREFIX "" so the files are base.dylib / base.dll rather than libbase.*,
	# which is the name idFileSystemLocal hands Sys_DLL_Load. INSTALL_NAME_DIR is
	# Mach-O's; a Windows DLL is found next to the .exe with no help.
	set_target_properties(${name} PROPERTIES PREFIX "")
	if(APPLE)
		set_target_properties(${name} PROPERTIES INSTALL_NAME_DIR "@executable_path")
	endif()
endfunction()

if(BASE AND NOT HARDLINK_GAME)
	add_game_library(base game ${src_game})
endif()

if(D3XP AND NOT HARDLINK_GAME)
	add_game_library(d3xp d3xp ${src_d3xp})
	target_compile_definitions(d3xp PRIVATE _D3XP CTF)
endif()

# The executable dlopen()s the game libraries at runtime, so CMake sees no
# dependency between them. Without this, building just the dhewm3 target - which
# is what IDE run configurations do - produces an executable that dies with
# "couldn't load game dynamic library 'base.dylib'".
if(CORE AND NOT HARDLINK_GAME)
	if(BASE)
		add_dependencies(dhewm3 base)
	endif()
	if(D3XP)
		add_dependencies(dhewm3 d3xp)
	endif()
endif()

if(is_multi_config)
	message(STATUS "Building dhewm3 for ${os} (build type is chosen at build time)")
else()
	message(STATUS "Building dhewm3 ${CMAKE_BUILD_TYPE} for ${os}")
endif()
if(APPLE)
	message(STATUS "  Architectures: ${CMAKE_OSX_ARCHITECTURES}")
endif()
