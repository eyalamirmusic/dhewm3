/*
===========================================================================

dhewm 3 on eacp - what macOS and iOS answer that eacp has no word for: the
machine's memory, its age, and the bundle's localized key names.

Everything else that used to be here and in sys/osx/macosx_misc.mm and
sys/ios/ios_main.mm - the paths, the clipboard, opening a URL - is written
once for every host in sys/eacp/Sys.cpp.

===========================================================================
*/

#import <Foundation/Foundation.h>

#include "sys/platform.h"
#include "sys/sys_public.h"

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

Com_ExecMachineSpec_f asks this one question of it: whether the machine is old
enough that stencil shadows should default off. DOOMController.mm answered with
Gestalt(gestaltNativeCPUtype), whose entire purpose is to tell a PowerPC G4
from a G5 - the answer has been "not old" on every Mac since 2005, and this
build needs Metal, so it is "not old" by construction, on iOS too.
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
OSX_GetLocalizedString

framework/KeyInput.cpp's names for a few keys, under MACOS_X - which iOS
defines too, so this is compiled for both.
==================
*/
const char* OSX_GetLocalizedString( const char* key )
{
	NSString *string = [[NSBundle mainBundle] localizedStringForKey:[NSString stringWithUTF8String:key]
															  value:@"No translation" table:nil];
	return [string UTF8String];
}
