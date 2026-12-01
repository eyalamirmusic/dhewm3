/*
===========================================================================

dhewm 3 on eacp - the Linux half of what sys/eacp/Platform.mm and
sys/osx/macosx_misc.mm are on macOS: where the game's files live, how much
memory the machine has, the clipboard, and opening a URL.

Everything else on the Sys_ side is sys/posix/, shared with macOS, and the
window, the input, the GPU and the main loop are eacp's (sys/eacp/Main.cpp).
The paths follow upstream dhewm3's sys/linux/main.cpp (deleted in 92eae3e):
the executable from /proc/self/exe and the save path from XDG_DATA_HOME. The
base path is the directory the executable is in, as it is on the other two
hosts, which is where a build's game libraries and its unpacked demo data are.

===========================================================================
*/

#include <errno.h>
#include <limits.h>
#include <locale.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <string>

#include <eacp/Core/App/Clipboard.h>

#include "sys/eacp/Platform.h"

#include "sys/platform.h"
#include "idlib/Str.h"
#include "framework/Common.h"
#include "framework/CmdSystem.h"
#include "sys/sys_local.h"
#include "sys/posix/posix_public.h"

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

static char base_path[PATH_MAX];
static char exe_path[PATH_MAX];
static char save_path[PATH_MAX];
static char config_path[PATH_MAX];

const char* Posix_GetExePath() {
	return exe_path;
}

const char* Posix_GetSavePath() {
	return save_path;
}

bool Sys_GetPath(sysPath_t type, idStr &path) {
	switch(type) {
	case PATH_BASE:
		path = base_path;
		return base_path[0] != '\0';

	case PATH_CONFIG:
		path = config_path;
		return true;

	case PATH_SAVE:
		path = save_path;
		return true;

	case PATH_EXE:
		path = exe_path;
		return exe_path[0] != '\0';
	}

	return false;
}

// $XDG_<name> if it is set and absolute (the spec says to ignore it otherwise),
// else $HOME/<fallback>, with /dhewm3 appended either way.
static void XdgPath( char *dst, size_t size, const char *xdgVar, const char *fallback ) {
	const char *xdg = getenv( xdgVar );
	if ( xdg != NULL && xdg[0] == '/' ) {
		D3_snprintfC99( dst, size, "%s/dhewm3", xdg );
		return;
	}

	const char *home = getenv( "HOME" );
	if ( home == NULL || home[0] == '\0' ) {
		home = ".";
	}
	D3_snprintfC99( dst, size, "%s/%s/dhewm3", home, fallback );
}

void Sys_InitPaths( void ) {
	// readlink() does not null-terminate.
	ssize_t len = readlink( "/proc/self/exe", exe_path, sizeof( exe_path ) - 1 );
	if ( len > 0 ) {
		exe_path[len] = '\0';
	} else {
		exe_path[0] = '\0';
	}

	XdgPath( save_path, sizeof( save_path ), "XDG_DATA_HOME", ".local/share" );
	XdgPath( config_path, sizeof( config_path ), "XDG_CONFIG_HOME", ".config" );

	idStr::Copynz( base_path, exe_path, sizeof( base_path ) );
	char *lastSlash = strrchr( base_path, '/' );
	if ( lastSlash ) {
		*lastSlash = '\0';
	} else {
		base_path[0] = '\0';
	}

	// Some ladspa plugins, which ALSA may load on OpenAL's behalf, call
	// setlocale(LC_ALL, ""), and a locale with ',' as its radix breaks every
	// scanf and strtod the engine does. Upstream's sys/linux/main.cpp pinned
	// the environment to "C" for that reason; so does this.
	setenv( "LC_ALL", "C", 1 );
}

/*
===============
Sys_Shutdown
===============
*/
void Sys_Shutdown( void ) {
	Posix_Shutdown();
}

/*
================
Sys_GetSystemRam
returns in megabytes
================
*/
int Sys_GetSystemRam( void ) {
	long count = sysconf( _SC_PHYS_PAGES );
	long pageSize = sysconf( _SC_PAGE_SIZE );

	if ( count == -1 || pageSize == -1 ) {
		return 1024;
	}

	int mb = (int)( (double)count * (double)pageSize / ( 1024 * 1024 ) );
	// round to the nearest 16Mb
	return ( mb + 8 ) & ~15;
}

/*
==================
Sys_DoStartProcess

If dofork is false this never returns: the current process is replaced. A
command line with spaces in it goes through system(), a single path is exec'd.
==================
*/
void Sys_DoStartProcess( const char *exeName, bool dofork ) {
	bool useSystem = strchr( exeName, ' ' ) != NULL;

	if ( dofork ) {
		pid_t pid = fork();
		if ( pid == -1 ) {
			printf( "fork failed: %s\n", strerror( errno ) );
			return;
		}
		if ( pid != 0 ) {
			return;
		}
	}

	if ( useSystem ) {
		if ( system( exeName ) == -1 ) {
			printf( "system failed: %s\n", strerror( errno ) );
		}
	} else {
		execl( exeName, exeName, (char *)NULL );
		printf( "execl %s failed: %s\n", exeName, strerror( errno ) );
	}

	_exit( 0 );
}

/*
==================
idSysLocal::OpenURL

Hands the URL to xdg-open, which picks the desktop's browser.
==================
*/
void idSysLocal::OpenURL( const char *url, bool doexit ) {
	static bool	quit_spamguard = false;

	if ( quit_spamguard ) {
		common->DPrintf( "Sys_OpenURL: already in a doexit sequence, ignoring %s\n", url );
		return;
	}

	common->Printf( "Open URL: %s\n", url );

	pid_t pid = fork();
	if ( pid == 0 ) {
		execlp( "xdg-open", "xdg-open", url, (char *)NULL );
		_exit( 127 );
	} else if ( pid == -1 ) {
		common->Printf( "OpenURL: fork failed: %s\n", strerror( errno ) );
	}

	if ( doexit ) {
		quit_spamguard = true;
		cmdSystem->BufferCommandText( CMD_EXEC_APPEND, "quit\n" );
	}
}

/*
==================
Sys_GetClipboardData
Sys_FreeClipboardData
Sys_SetClipboardData

eacp's clipboard, which speaks X11 or Wayland depending on the session.
Sys_GetClipboardData hands back a Mem_Alloc'd copy, or NULL when the clipboard
holds no text - every caller checks.
==================
*/
char *Sys_GetClipboardData( void ) {
	std::string text = eacp::Clipboard::getText();

	if ( text.empty() ) {
		return NULL;
	}

	char *data = (char *)Mem_Alloc( text.size() + 1 );
	memcpy( data, text.c_str(), text.size() + 1 );

	return data;
}

void Sys_FreeClipboardData( char *data ) {
	Mem_Free( data );
}

void Sys_SetClipboardData( const char *string ) {
	eacp::Clipboard::copyText( string );
}
