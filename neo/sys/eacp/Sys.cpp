/*
===========================================================================

dhewm 3 on eacp - the Sys_ layer every host shares.

Where the game's files are, listing and making directories, the game
libraries, the clipboard, opening a URL, starting a process and the fatal
error's alert: each of these used to be written once per platform (against
NSBundle and NSPasteboard, UIPasteboard, /proc and xdg-open, SHGetFolderPath,
OpenClipboard, LoadLibrary and ShellExecute, dlopen and fork) and is written
once here against eacp, which has all of them.

The sockets are shared the same way, in sys/eacp/Net.cpp. What is left per
platform is what eacp has no word for: the precise clock, the crash
handlers, the terminal, the registry, the machine's memory size
(sys/posix/, sys/win32/, sys/web/, sys/eacp/Platform-Apple.mm).

===========================================================================
*/

#include "Platform.h"

#include <eacp/Core/App/Alert.h>
#include <eacp/Core/App/AppEnvironment.h>
#include <eacp/Core/App/AppShell.h>
#include <eacp/Core/App/Clipboard.h>
#include <eacp/Core/Plugins/DynamicLibrary.h>
#include <eacp/Core/Process/Process.h>
#include <eacp/Core/Threads/EventLoop.h>
#include <eacp/Core/Threads/ThreadUtils.h>
#include <eacp/Core/Utils/Environment.h>
#include <eacp/Core/Utils/Files.h>
#include <eacp/Core/Utils/Time.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>

#include "sys/platform.h"
#include "idlib/Str.h"
#include "idlib/containers/StrList.h"
#include "framework/Common.h"
#include "framework/CmdSystem.h"
#include "framework/CVarSystem.h"
#include "framework/Licensee.h"
#include "sys/sys_local.h"

using eacp::FilePath;
using eacp::getEnvValue;
using eacp::setEnv;
namespace Apps = eacp::Apps;
namespace Clipboard = eacp::Clipboard;
namespace Files = eacp::Files;
namespace Plugins = eacp::Plugins;
namespace Processes = eacp::Processes;
namespace Threads = eacp::Threads;
namespace Time = eacp::Time;

/*
===============================================================================

	Paths

===============================================================================
*/

namespace {

std::string basePath;
std::string exePath;
std::string savePath;
std::string configPath;

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
// $XDG_<name>/dhewm3 if it is set and absolute (the spec says to ignore it
// otherwise), else $HOME/<fallback>/dhewm3.
FilePath XdgDirectory( const char *variable, const char *fallback ) {
	auto directory = FilePath { getEnvValue( variable ) };

	if ( !directory.isAbsolute() ) {
		directory = FilePath::homeDirectory() / fallback;
	}

	return directory / "dhewm3";
}
#endif

#if defined(__APPLE__)
// Nothing in the engine reads the working directory, so all this decides is
// where a relative path typed at the console lands - which should be the
// directory that has the game data in it, PATH_BASE.
bool MakeCurrent( const std::string &directory ) {
	std::error_code error;
	std::filesystem::current_path( std::filesystem::path( directory ), error );
	return !error;
}
#endif

#ifdef _WIN32
/*
The directory the executable is in, if it has the game data - base/, or the
demo's demo/demo00.pk4 - or else a Doom 3 the registry knows of. Asked again
every time, warnings included, as it always was on Windows.
*/
bool WindowsBasePath( idStr &path ) {
	if ( !exePath.empty() ) {
		path = exePath.c_str();
		path.StripFilename();

		idStr s = path;
		s.AppendPath( BASE_GAMEDIR );
		if ( Files::isDirectory( Sys_FilePath( s.c_str() ) ) ) {
			common->Warning( "using path of executable: %s", path.c_str() );
			return true;
		}

		s = path + "/demo/demo00.pk4";
		if ( Files::isFile( Sys_FilePath( s.c_str() ) ) ) {
			common->Warning( "using path of executable (seems to contain demo game data): %s ", path.c_str() );
			return true;
		}

		common->Warning( "base path '%s' does not exist", s.c_str() );
	}

	// Note: apparently there is no registry entry for the Doom 3 Demo
	std::string installed;
	if ( Win_FindInstalledDoom3( installed ) ) {
		path = installed.c_str();
		return true;
	}

	common->Warning( "vanilla doom3 path not found either" );
	return false;
}
#endif

} // namespace

#ifndef _WIN32
FilePath Sys_FilePath( const char *enginePath ) {
	return FilePath { enginePath };
}

std::string Sys_EnginePath( const FilePath &path ) {
	return path.str();
}
#endif

/*
==============
Sys_InitPaths

  macOS		base:	the directory the .app is in, where a build's game
					libraries and its unpacked demo data are
			save:	~/Library/Application Support/dhewm3
  iOS		base:	the app's Documents, shared through the Files app
			save:	<container>/Library/Application Support/dhewm3
  Linux		base:	the directory the executable is in
			save:	$XDG_DATA_HOME/dhewm3, or ~/.local/share/dhewm3
			config:	$XDG_CONFIG_HOME/dhewm3, or ~/.config/dhewm3
  Windows	base:	see WindowsBasePath
			save:	Documents/My Games/dhewm3
  Web		base:	/dhewm3, which the page's game data is unpacked into
			save:	/home/web_user/dhewm3, which sys/web/Storage.js keeps

PATH_CONFIG is PATH_SAVE except on Linux. PATH_EXE is the executable, or the
.app bundle on macOS and iOS.
==============
*/
void Sys_InitPaths( void ) {
#if defined(__EMSCRIPTEN__)
	basePath = "/dhewm3";
	exePath = "/dhewm3/dhewm3";
	savePath = "/home/web_user/dhewm3";

	Files::createDirectories( basePath );
	Files::createDirectories( savePath );
#else
	const auto application = Files::applicationPath();
	exePath = Sys_EnginePath( application );

  #if defined(D3_IOS)
	basePath = FilePath::documentsDirectory().str();
	savePath = ( FilePath::appDataDirectory() / "dhewm3" ).str();

	Files::createDirectories( basePath );
	Files::createDirectories( savePath );

	MakeCurrent( basePath );
  #elif defined(__APPLE__)
	basePath = application.parentDirectory().str();
	savePath = ( FilePath::appDataDirectory() / "dhewm3" ).str();

	if ( !MakeCurrent( basePath ) ) {
		Sys_Error( "Could not change to the directory holding %s", exePath.c_str() );
	}
  #elif defined(_WIN32)
	// PATH_BASE is looked for when it is asked for (WindowsBasePath).
	const auto documents = FilePath::documentsDirectory();
	if ( !documents.empty() ) {
		savePath = Sys_EnginePath( documents ) + "/My Games/dhewm3";
	}
  #else
	basePath = application.parentDirectory().str();
	savePath = XdgDirectory( "XDG_DATA_HOME", ".local/share" ).str();
	configPath = XdgDirectory( "XDG_CONFIG_HOME", ".config" ).str();

	// Some ladspa plugins, which ALSA may load on the sound backend's behalf,
	// call setlocale(LC_ALL, ""), and a locale with ',' as its radix breaks
	// every scanf and strtod the engine does. Upstream's sys/linux/main.cpp
	// pinned the environment to "C" for that reason; so does this.
	setEnv( "LC_ALL", "C" );
  #endif
#endif

	if ( configPath.empty() ) {
		configPath = savePath;
	}
}

const char *Sys_SavePath( void ) {
	return savePath.c_str();
}

bool Sys_GetPath( sysPath_t type, idStr &path ) {
	switch ( type ) {
	case PATH_BASE:
#ifdef _WIN32
		return WindowsBasePath( path );
#else
		path = basePath.c_str();
		return !basePath.empty();
#endif

	case PATH_CONFIG:
	case PATH_SAVE:
		if ( savePath.empty() ) {
			Sys_Error( "ERROR: Couldn't get dir to home path" );
			return false;
		}
		path = type == PATH_CONFIG ? configPath.c_str() : savePath.c_str();
		return true;

	case PATH_EXE:
		path = exePath.c_str();
		return !exePath.empty();
	}

	return false;
}

/*
===============================================================================

	Directories

===============================================================================
*/

/*
================
Sys_Mkdir

Every missing parent too, which the engine never asks for (it makes a path
one directory at a time) and does not mind.
================
*/
void Sys_Mkdir( const char *path ) {
	Files::createDirectories( Sys_FilePath( path ) );
}

/*
================
Sys_ListFiles

The names in directory, without recursing. extension is ".ext" for the files
with that extension (case ignored), "" for every file, or "/" for the
directories - which, as opendir and _findfirst both had it, include "." and
"..". Hidden entries are listed, and a symlink counts as what it points at.
-1 when the directory cannot be read.
================
*/
int Sys_ListFiles( const char *directory, const char *extension, idStrList &list ) {
	const bool debug = cvarSystem->GetCVarBool( "fs_debug" );

	list.Clear();

	if ( !extension ) {
		extension = "";
	}

	// passing a slash as extension will find directories
	bool dironly = false;
	if ( extension[0] == '/' && extension[1] == '\0' ) {
		extension = "";
		dironly = true;
	}

	const std::string pattern = extension[0] != '\0' ? std::string( "*" ) + extension : std::string();

	if ( dironly ) {
		list.Append( "." );
		list.Append( ".." );
	}

	Files::DirectoryOptions options;
	options.includeHidden = true;

	const bool readable = Files::forEachEntry( Sys_FilePath( directory ), options,
		[&]( const Files::DirectoryEntry &entry ) {
			bool isDirectory = entry.kind == Files::EntryKind::directory;
			bool exists = true;

			if ( entry.kind == Files::EntryKind::symlink ) {
				isDirectory = Files::isDirectory( entry.path );
				exists = isDirectory || Files::exists( entry.path );
			}

			if ( !exists || isDirectory != dironly ) {
				return Files::Visit::next;
			}

			if ( !pattern.empty() && !Files::matchesWildcard( entry.path.fileName(), pattern ) ) {
				return Files::Visit::next;
			}

			idStr name = Sys_EnginePath( entry.path ).c_str();
			name.StripPath();
			list.Append( name );

			return Files::Visit::next;
		} );

	if ( !readable ) {
		list.Clear();
		if ( debug ) {
			common->Printf( "Sys_ListFiles: opendir %s failed\n", directory );
		}
		return -1;
	}

	if ( debug ) {
		common->Printf( "Sys_ListFiles: %d entries in %s\n", list.Num(), directory );
	}

	return list.Num();
}

/*
===============================================================================

	Game libraries

	The handle is a Plugins::DynamicLibrary, owned until Sys_DLL_Unload. The web
	has none to load: eacp's answer there is always a failure, as dlopen's was.

===============================================================================
*/

uintptr_t Sys_DLL_Load( const char *path ) {
	auto library = std::make_unique<Plugins::DynamicLibrary>();
	const auto file = Sys_FilePath( path );

	if ( library->open( file ) ) {
		return (uintptr_t)library.release();
	}

	// Not being there is expected: the engine tries several places in turn. A
	// library that is there and still did not load is worth saying why - the
	// wrong architecture (hence naming this build's), a missing symbol, its
	// permissions.
	if ( Files::exists( file ) ) {
		common->Warning( "Failed to load lib '%s' even though it exists (this build of dhewm3 is %s)! Reason: %s\n",
		                 path, D3_ARCH, library->lastError().c_str() );
	}

	return 0;
}

void *Sys_DLL_GetProcAddress( uintptr_t handle, const char *sym ) {
	if ( !handle ) {
		return NULL;
	}

	void *address = ( (Plugins::DynamicLibrary *)handle )->findSymbol( sym );
	if ( address == NULL ) {
		Sys_Printf( "Sys_DLL_GetProcAddress: '%s' not found\n", sym );
	}
	return address;
}

void Sys_DLL_Unload( uintptr_t handle ) {
	delete (Plugins::DynamicLibrary *)handle;
}

/*
===============================================================================

	Clipboard

	Sys_GetClipboardData hands back a Mem_Alloc'd copy, which
	Sys_FreeClipboardData frees, or NULL when the clipboard holds no text -
	every caller checks.

===============================================================================
*/

char *Sys_GetClipboardData( void ) {
	const std::string text = Clipboard::getText();

	if ( text.empty() ) {
		return NULL;
	}

	char *data = (char *)Mem_Alloc( (int)text.size() + 1 );
	memcpy( data, text.c_str(), text.size() + 1 );

	return data;
}

void Sys_FreeClipboardData( char *data ) {
	Mem_Free( data );
}

void Sys_SetClipboardData( const char *string ) {
	Clipboard::copyText( string );
}

/*
===============================================================================

	URLs and processes

===============================================================================
*/

/*
==================
idSysLocal::OpenURL

The system's handler for it - a browser, or a new tab on the web. doexit
then quits the game, except on iOS, where an app does not quit itself, and on
the web, where that would only end the game behind the tab it just opened.
==================
*/
void idSysLocal::OpenURL( const char *url, bool doexit ) {
	static bool	quit_spamguard = false;

	if ( quit_spamguard ) {
		common->DPrintf( "Sys_OpenURL: already in a doexit sequence, ignoring %s\n", url );
		return;
	}

	common->Printf( "Open URL: %s\n", url );

	if ( Threads::isMainThread() ) {
		Apps::openExternalURL( url );
	} else {
		Threads::callAsync( [link = std::string( url )] { Apps::openExternalURL( link ); } );
	}

#if defined(D3_IOS) || defined(__EMSCRIPTEN__)
	(void)doexit;
#else
	if ( doexit ) {
		quit_spamguard = true;
		cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "quit\n" );
	}
#endif
}

namespace {

// The command line idSysLocal::StartProcess left to be started on the way out.
char exitProcess[1024];

// A whole command line, started on its own (detached) and not waited for.
// iOS and the web start no processes: eacp reports that as not launched.
bool LaunchProcess( const char *commandLine ) {
	Processes::ProcessOptions options;
	options.commandLine = commandLine;
	options.detached = true;

	Processes::Process process( std::move( options ) );
	return process.launched();
}

} // namespace

/*
==================
idSysLocal::StartProcess

Starts it now, or with quit, once the game has shut down and freed what it
holds (Sys_StartExitProcess, from Sys_Quit), quitting it first.
==================
*/
void idSysLocal::StartProcess( const char *exeName, bool quit ) {
	if ( quit ) {
		common->DPrintf( "Sys_StartProcess %s (delaying until final exit)\n", exeName );
		idStr::Copynz( exitProcess, exeName, sizeof( exitProcess ) );
		cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "quit\n" );
		return;
	}

	common->DPrintf( "Sys_StartProcess %s\n", exeName );
	if ( !LaunchProcess( exeName ) ) {
		common->Warning( "Could not start process: '%s'", exeName );
	}
}

void Sys_StartExitProcess( void ) {
	if ( exitProcess[0] == '\0' ) {
		return;
	}

	if ( !LaunchProcess( exitProcess ) ) {
		printf( "Could not start process: '%s'\n", exitProcess );
	}
	exitProcess[0] = '\0';
}

/*
===============================================================================

	The fatal error's alert

===============================================================================
*/

namespace {
std::atomic<bool> showingFatalError { false };
}

bool Sys_IsShowingFatalError( void ) {
	return showingFatalError;
}

/*
==================
Sys_ShowFatalError

eacp's alert is asynchronous - it comes up on a later turn of the event loop -
and Sys_Error must not return, so this turns the loop until it is answered.
Off the main thread, it waits while the main thread shows it. Before the loop
runs and after it has ended, there is no turn to come, and eacp logs the alert
rather than showing it - except on Windows, where it is shown directly, as
MessageBox was: a windowed process whose stdout is a file would otherwise look
like the game vanishing on startup for no reason.

An error raised while the alert is up is only logged: one alert is the story.
==================
*/
void Sys_ShowFatalError( const char *text ) {
	if ( showingFatalError.exchange( true ) ) {
		return;
	}

	Apps::AlertOptions options;
	options.title = GAME_NAME " - fatal error";
	options.message = text;
	options.icon = Apps::AlertIcon::error;

	auto answered = std::make_shared<std::atomic<bool>>( false );
	auto onDismissed = [answered]( int ) { *answered = true; };

#ifdef _WIN32
	if ( !Threads::isEventLoopRunning() && !Apps::getAppEnvironment().headless ) {
		Apps::Detail::showNativeAlert( Apps::Detail::resolveAlertOptions( options ), onDismissed );
		return;
	}
#endif

	Apps::showAlert( options, onDismissed );

	if ( Threads::isMainThread() ) {
		Threads::runEventLoopUntil( [answered] { return answered->load(); },
		                            Time::MS { 24ll * 60 * 60 * 1000 } );
		return;
	}

	while ( !*answered && Threads::isEventLoopRunning() ) {
		std::this_thread::sleep_for( std::chrono::milliseconds( 50 ) );
	}
}
