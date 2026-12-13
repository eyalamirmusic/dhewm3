#include "App.h"

#include "GameData.h"
#include "Platform.h"

#include "sys/platform.h"

#ifndef _WIN32
	#include "sys/posix/posix_public.h"
#endif

int main(int argc, char** argv)
{
	// A copy GameData::restart() started waits for the one it replaces to be
	// gone, before the log is opened and before eacp's loop starts (GameData.h).
	dhewm3::GameData::waitForRestartingCopy();

	// Before anything reads a path or prints a line: the paths first, because
	// the log is opened in PATH_SAVE and the file system is built on
	// PATH_BASE; then the log, the clock and the crash handlers, which each
	// host spells its own way.
	Sys_InitPaths();

#ifdef _WIN32
	Win_EarlyInit();
#else
	Posix_InitSignalHandlers();
#endif

	// argv is snapshotted into the app environment here and read back in
	// View::startEngine - common->Init runs from the view, once there is a
	// window for the renderer to eventually come up in.
	return eacp::Apps::run<dhewm3::App>(argc, argv);
}
