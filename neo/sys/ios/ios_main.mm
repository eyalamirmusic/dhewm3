/*
===========================================================================

dhewm 3 on eacp - the iOS half of the Sys_ layer.

What sys/eacp/Platform.mm and sys/osx/macosx_misc.mm are on macOS, minus
AppKit: the paths, the memory size, the machine-age question, the clipboard,
URLs and localized key names. Everything else - the clock, the file system,
the console log, the sockets - is sys/posix/ like on macOS, and the window,
the input, the GPU (Metal) and the main loop are eacp's, like everywhere.

An iOS app lives in a sandbox, so the paths are its containers rather than
the directory the executable sits in:

  PATH_BASE   <app data container>/Documents - where base/ or demo/ go.
              The Info.plist shares Documents through the Files app and
              iTunes/Finder file sharing (UIFileSharingEnabled), which is how
              game data gets onto a device. Without any, sys/eacp/DemoData.cpp
              fetches the demo, as on macOS.
  PATH_SAVE   <app data container>/Library/Application Support/dhewm3 -
  PATH_CONFIG the config, savegames and dhewm3log.txt.
  PATH_EXE    the .app bundle, which is read-only and holds no game code: the
              game is compiled into the executable (HARDLINK_GAME), because an
              iOS app may not dlopen a library it did not ship signed.

===========================================================================
*/

#include "sys/eacp/Platform.h"

#include <sys/param.h>
#include <sys/sysctl.h>
#include <sys/types.h>

#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>

#include "sys/platform.h"
#include "sys/sys_local.h"
#include "idlib/Str.h"
#include "framework/Common.h"
#include "sys/posix/posix_public.h"

static char base_path[MAXPATHLEN];
static char exe_path[MAXPATHLEN];
static char save_path[MAXPATHLEN];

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
		return true;

	case PATH_CONFIG:
	case PATH_SAVE:
		path = save_path;
		return true;

	case PATH_EXE:
		path = exe_path;
		return true;
	}

	return false;
}

static void CopyDirectory(NSSearchPathDirectory which, char *out, size_t size) {
	NSArray<NSString *> *dirs = NSSearchPathForDirectoriesInDomains(which, NSUserDomainMask, YES);
	NSString *dir = dirs.count > 0 ? dirs[0] : NSHomeDirectory();
	idStr::Copynz(out, [dir fileSystemRepresentation], size);
}

void Sys_InitPaths( void ) {
	NSBundle *bundle = [NSBundle mainBundle];

	idStr::Copynz(exe_path, [[bundle bundlePath] fileSystemRepresentation], sizeof(exe_path));

	CopyDirectory(NSDocumentDirectory, base_path, sizeof(base_path));

	char support[MAXPATHLEN];
	CopyDirectory(NSApplicationSupportDirectory, support, sizeof(support));
	D3_snprintfC99(save_path, sizeof(save_path), "%s/dhewm3", support);

	NSFileManager *fm = [NSFileManager defaultManager];
	[fm createDirectoryAtPath:[NSString stringWithUTF8String:base_path]
		withIntermediateDirectories:YES attributes:nil error:nil];
	[fm createDirectoryAtPath:[NSString stringWithUTF8String:save_path]
		withIntermediateDirectories:YES attributes:nil error:nil];

	// As on macOS: nothing in the engine reads the working directory, so this
	// only decides where a relative path typed at the console lands.
	[fm changeCurrentDirectoryPath:[NSString stringWithUTF8String:base_path]];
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
	unsigned long long memsize = [NSProcessInfo processInfo].physicalMemory;

	if (memsize > 0)
		return (int)(memsize / (1024*1024));

	return 1024;
}

/*
================
OSX_GetCPUIdentification

Every device this runs on has Metal, so it is never "old" (see the macOS one).
================
*/
bool OSX_GetCPUIdentification( int& cpuId, bool& oldArchitecture )
{
	cpuId = 0;
	oldArchitecture = false;
	return true;
}

/*
==================
idSysLocal::OpenURL
==================
*/
void idSysLocal::OpenURL( const char *url, bool doexit ) {
	static bool	quit_spamguard = false;

	if ( quit_spamguard ) {
		common->DPrintf( "Sys_OpenURL: already in a doexit sequence, ignoring %s\n", url );
		return;
	}

	common->Printf("Open URL: %s\n", url);

	NSURL *nsurl = [NSURL URLWithString:[NSString stringWithUTF8String:url]];
	if ( nsurl != nil ) {
		dispatch_async(dispatch_get_main_queue(), ^{
			[[UIApplication sharedApplication] openURL:nsurl options:@{} completionHandler:nil];
		});
	}

	// An iOS app does not quit itself; the system does that.
	(void)doexit;
}

/*
==================
Sys_DoStartProcess

There is no starting another process on iOS.
==================
*/
void Sys_DoStartProcess( const char *exeName, bool dofork = true ) {
	common->Printf( "Sys_DoStartProcess: not available on iOS (%s)\n", exeName );
}

/*
==================
Sys_GetClipboardData
Sys_FreeClipboardData
Sys_SetClipboardData
==================
*/
char *Sys_GetClipboardData( void ) {
	NSString *text = [UIPasteboard generalPasteboard].string;

	if ( text == nil ) {
		return NULL;
	}

	const char *utf8 = [text UTF8String];
	if ( utf8 == NULL ) {
		return NULL;
	}

	size_t	len = strlen( utf8 );
	char *	data = (char *)Mem_Alloc( len + 1 );
	memcpy( data, utf8, len + 1 );

	return data;
}

void Sys_FreeClipboardData( char *data ) {
	Mem_Free( data );
}

void Sys_SetClipboardData( const char *string ) {
	[UIPasteboard generalPasteboard].string = [NSString stringWithUTF8String:string];
}

/*
==================
OSX_GetLocalizedString
==================
*/
const char* OSX_GetLocalizedString( const char* key )
{
	NSString *string = [[NSBundle mainBundle] localizedStringForKey:[NSString stringWithUTF8String:key]
															  value:@"No translation" table:nil];
	return [string UTF8String];
}
