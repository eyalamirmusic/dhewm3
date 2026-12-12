#include "GameData.h"

#include <eacp/Core/App/App.h>
#include <eacp/Core/App/AppEnvironment.h>
#include <eacp/Core/Utils/FilePath.h>
#include <eacp/Core/Utils/StdPath.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>

#if defined(_WIN32)
	#define WIN32_LEAN_AND_MEAN
	#include <windows.h>
#elif !defined(__EMSCRIPTEN__)
	#include <spawn.h>
	#include <unistd.h>
#endif

#include "sys/platform.h"
#include "framework/Common.h"
#include "framework/CmdSystem.h"
#include "framework/CVarSystem.h"
#include "sys/sys_public.h"
#include "sys/sys_imgui.h"

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
extern char** environ;
#endif

namespace dhewm3::GameData
{
namespace
{
namespace fs = std::filesystem;

fs::path pathOf(const std::string& utf8)
{
    return eacp::toStdPath(eacp::FilePath {utf8});
}

std::string utf8Of(const fs::path& path)
{
    const auto text = path.u8string();
    return std::string {text.begin(), text.end()};
}

std::string lowered(std::string text)
{
    for (auto& c: text)
        c = (char) std::tolower((unsigned char) c);

    return text;
}

// A directory's regular files by lower-case name, with their sizes: pk4 names
// are matched case-insensitively, as the engine's own listing does
// (Sys_ListFiles), and a CD copy on a case-sensitive file system is upper case.
std::map<std::string, std::uintmax_t> filesIn(const fs::path& directory)
{
    auto files = std::map<std::string, std::uintmax_t> {};
    auto error = std::error_code {};

    for (auto it = fs::directory_iterator {directory, error};
         !error && it != fs::directory_iterator {};
         it.increment(error))
    {
        auto entryError = std::error_code {};

        if (!it->is_regular_file(entryError))
            continue;

        files[lowered(utf8Of(it->path().filename()))] = it->file_size(entryError);
    }

    return files;
}

// The directory under `parent` whose name is `name` in any case.
fs::path childDirectory(const fs::path& parent, const std::string& name)
{
    auto error = std::error_code {};

    if (fs::is_directory(parent / name, error))
        return parent / name;

    for (auto it = fs::directory_iterator {parent, error};
         !error && it != fs::directory_iterator {};
         it.increment(error))
    {
        auto entryError = std::error_code {};

        if (it->is_directory(entryError) && lowered(utf8Of(it->path().filename())) == name)
            return it->path();
    }

    return {};
}

std::string pakName(int number)
{
    char name[16] = {};
    idStr::snPrintf(name, sizeof(name), "pak%03d.pk4", number);
    return name;
}

// The paks of the 1.3.1 retail game: 000-004 came on the discs, 005-008 with
// the patches. Only names and sizes are looked at; what is in them is the
// engine's business, and it says so loudly enough when a pak is damaged.
constexpr auto basePaks = 9;
constexpr auto discPaks = 5;
constexpr auto d3xpPaks = 2;

// Which of pak000 .. pak<count-1> are there, as bits; `empty` is the first one
// that is there with nothing in it.
unsigned paksIn(const std::map<std::string, std::uintmax_t>& files, int count, std::string& empty)
{
    auto found = 0u;

    for (auto i = 0; i < count; ++i)
    {
        const auto it = files.find(pakName(i));

        if (it == files.end())
            continue;

        if (it->second == 0 && empty.empty())
            empty = it->first;

        found |= 1u << i;
    }

    return found;
}

unsigned allPaks(int count)
{
    return (1u << count) - 1u;
}

int countOf(unsigned bits)
{
    auto count = 0;

    for (; bits != 0; bits &= bits - 1)
        ++count;

    return count;
}

// Where in or around what was chosen the Doom 3 root may be.
std::vector<fs::path> candidateRoots(const fs::path& chosen)
{
    auto roots = std::vector<fs::path> {};
    const auto name = lowered(utf8Of(chosen.filename()));

    // base/ itself
    if (name == "base")
        roots.push_back(chosen.parent_path());

    // A Mac Doom 3.app (the retail one and the Steam one keep the game data
    // inside the bundle), or the folder an installer put one in.
    if (name.size() > 4 && name.compare(name.size() - 4, 4, ".app") == 0)
        roots.push_back(chosen / "Contents" / "Resources");

    roots.push_back(chosen);

    auto error = std::error_code {};

    for (auto it = fs::directory_iterator {chosen, error};
         !error && it != fs::directory_iterator {};
         it.increment(error))
    {
        const auto child = lowered(utf8Of(it->path().filename()));

        if (child.size() > 4 && child.compare(child.size() - 4, 4, ".app") == 0)
            roots.push_back(it->path() / "Contents" / "Resources");
    }

    return roots;
}

std::string configFile()
{
    auto path = idStr {};

    if (!Sys_GetPath(PATH_CONFIG, path))
        return {};

    return utf8Of(pathOf(path.c_str()) / "gamedata.txt");
}

#ifndef __EMSCRIPTEN__
// The usual places a Doom 3 is installed, looked at before the demo is
// downloaded. The first that holds the whole game wins.
std::vector<std::string> usualInstalls()
{
    auto places = std::vector<std::string> {};
    const auto* home = std::getenv("HOME");
    const auto homeDir = std::string {home != nullptr ? home : ""};

#if defined(__APPLE__)
    for (const auto* folder: {"/Applications", "~/Applications"})
    {
        auto base = std::string {folder};

        if (base[0] == '~')
        {
            if (homeDir.empty())
                continue;
            base = homeDir + base.substr(1);
        }

        for (const auto* name: {"Doom 3", "Doom 3.app", "Doom3", "Doom3.app", "DOOM 3", "DOOM 3.app"})
            places.push_back(base + "/" + name);
    }

    if (!homeDir.empty())
        places.push_back(homeDir + "/Library/Application Support/Steam/steamapps/common/Doom 3");
#elif defined(_WIN32)
    for (const auto* variable: {"ProgramFiles(x86)", "ProgramFiles"})
    {
        const auto* programs = std::getenv(variable);

        if (programs == nullptr)
            continue;

        places.push_back(std::string {programs} + "\\Steam\\steamapps\\common\\Doom 3");
        places.push_back(std::string {programs} + "\\Doom 3");
        places.push_back(std::string {programs} + "\\GOG Galaxy\\Games\\Doom 3");
    }
    places.push_back("C:\\GOG Games\\Doom 3");
#else
    if (!homeDir.empty())
    {
        places.push_back(homeDir + "/.local/share/Steam/steamapps/common/Doom 3");
        places.push_back(homeDir + "/.steam/steam/steamapps/common/Doom 3");
    }
    places.push_back("/usr/share/games/doom3");
    places.push_back("/usr/local/share/games/doom3");
#endif

    return places;
}
#endif

std::string trimmed(const std::string& text)
{
    const auto first = text.find_first_not_of(" \t\r\n");

    if (first == std::string::npos)
        return {};

    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

Source currentSource = Source::found;

#if defined(_WIN32)
// The process id of the copy that restart() is replacing, for the new copy.
constexpr auto restartingCopyVariable = L"DHEWM3_RESTARTED_FROM";
#endif

#if !defined(__EMSCRIPTEN__)
bool restartWanted = false;

// atexit: the engine has shut down and written its config by now (Sys_Quit is
// how it leaves), so the new copy reads what this one wrote.
void relaunchOnExit()
{
    if (!restartWanted)
        return;

    restartWanted = false;

    const auto& args = eacp::Apps::getAppEnvironment().commandLineArgs;
    auto exe = idStr {};
    Sys_GetPath(PATH_EXE, exe);

#if defined(__APPLE__)
    // PATH_EXE is the bundle. Started through Launch Services rather than by
    // exec, so it is a proper app again - in the Dock, brought to the front -
    // and -n because this copy is still running while it does.
    auto argv = std::vector<std::string> {"/usr/bin/open", "-n", exe.c_str()};

    if (args.size() > 1)
    {
        argv.push_back("--args");

        for (std::size_t i = 1; i < args.size(); ++i)
            argv.push_back(args[i]);
    }

    auto pointers = std::vector<char*> {};

    for (auto& argument: argv)
        pointers.push_back(argument.data());

    pointers.push_back(nullptr);

    auto pid = pid_t {};

    if (posix_spawn(&pid, pointers[0], nullptr, nullptr, pointers.data(), environ) != 0)
        fprintf(stderr, "dhewm3: could not start again (%s)\n", exe.c_str());
#elif defined(_WIN32)
    wchar_t module[MAX_PATH * 4] = {};
    GetModuleFileNameW(nullptr, module, (DWORD) (sizeof(module) / sizeof(module[0])));

    auto commandLine = std::wstring {GetCommandLineW()};

    // Inherited by the new copy, which waits for this one to be gone before
    // its event loop starts (waitForRestartingCopy).
    SetEnvironmentVariableW(restartingCopyVariable,
                            std::to_wstring(GetCurrentProcessId()).c_str());

    auto startup = STARTUPINFOW {};
    startup.cb = sizeof(startup);
    auto process = PROCESS_INFORMATION {};

    if (CreateProcessW(module, commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr,
                       nullptr, &startup, &process))
    {
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
    (void) args;
#else
    // The same executable in place of this process.
    auto argv = std::vector<std::string> {exe.c_str()};

    for (std::size_t i = 1; i < args.size(); ++i)
        argv.push_back(args[i]);

    auto pointers = std::vector<char*> {};

    for (auto& argument: argv)
        pointers.push_back(argument.data());

    pointers.push_back(nullptr);

    fflush(nullptr);
    execv(pointers[0], pointers.data());
    fprintf(stderr, "dhewm3: could not start again (%s)\n", exe.c_str());
#endif
}
#endif
} // namespace

Check checkFolder(const std::string& chosenText)
{
    auto result = Check {};

    if (chosenText.empty())
    {
        result.problem = "No folder was chosen.";
        return result;
    }

    const auto chosen = pathOf(chosenText);
    auto error = std::error_code {};

    if (!fs::is_directory(chosen, error))
    {
        result.problem = "That is not a folder.";
        return result;
    }

    // The most complete of the places it may be, so a folder with an old copy
    // beside a patched one is judged by the patched one.
    auto anyBase = false;
    auto best = 0u;
    auto bestEmpty = std::string {};

    for (const auto& root: candidateRoots(chosen))
    {
        const auto base = childDirectory(root, "base");

        if (base.empty())
            continue;

        anyBase = true;
        auto empty = std::string {};
        const auto found = paksIn(filesIn(base), basePaks, empty);

        if (found == allPaks(basePaks) && empty.empty())
        {
            result.ok = true;
            result.root = utf8Of(root);

            const auto d3xp = childDirectory(root, "d3xp");
            auto d3xpEmpty = std::string {};
            result.hasD3xp = !d3xp.empty()
                             && paksIn(filesIn(d3xp), d3xpPaks, d3xpEmpty) == allPaks(d3xpPaks)
                             && d3xpEmpty.empty();
            return result;
        }

        if (countOf(found) > countOf(best))
        {
            best = found;
            bestEmpty = empty;
        }
    }

    if (!anyBase)
        result.problem = "There is no base folder in it. Choose the Doom 3 folder: "
                         "the one with base in it.";
    else if (!bestEmpty.empty())
        result.problem = "base/" + bestEmpty + " is empty: the copy is incomplete.";
    else if (best == allPaks(discPaks))
        result.problem = "Only pak000-pak004 are there: the 1.3.1 patch is needed "
                         "(it adds pak005-pak008).";
    else if (best == 0)
        result.problem = "base has no pak000.pk4 - pak008.pk4 in it. This is not "
                         "the full Doom 3 (the demo's data does not count).";
    else
    {
        auto missing = std::string {};

        for (auto i = 0; i < basePaks; ++i)
            if ((best & (1u << i)) == 0)
                missing += (missing.empty() ? "" : ", ") + pakName(i);

        result.problem = "base is missing " + missing + ": the copy is incomplete.";
    }

    return result;
}

Choice load()
{
    auto choice = Choice {};
    const auto file = configFile();

    if (file.empty())
        return choice;

    auto in = std::ifstream {pathOf(file)};
    auto line = std::string {};

    while (std::getline(in, line))
    {
        line = trimmed(line);

        if (line.empty() || line[0] == '#')
            continue;

        const auto equals = line.find('=');

        if (equals == std::string::npos)
            continue;

        const auto key = trimmed(line.substr(0, equals));
        const auto value = trimmed(line.substr(equals + 1));

        if (key == "data" && value == "demo")
            choice.kind = Choice::Kind::demo;
        else if (key == "basepath" && !value.empty())
        {
            choice.kind = Choice::Kind::folder;
            choice.basepath = value;
        }
        else if (key == "game")
            choice.game = value;
    }

    return choice;
}

bool save(const Choice& choice)
{
    const auto file = configFile();

    if (file.empty())
        return false;

    auto error = std::error_code {};
    fs::create_directories(pathOf(file).parent_path(), error);

    auto out = std::ofstream {pathOf(file), std::ios::trunc};
    out << "# The game data dhewm3 starts on, as chosen in the app (sys/eacp/GameData.cpp).\n"
           "# A +set fs_basepath on the command line still wins.\n";

    switch (choice.kind)
    {
        case Choice::Kind::none:
            break;

        case Choice::Kind::demo:
            out << "data=demo\n";
            break;

        case Choice::Kind::folder:
            out << "basepath=" << choice.basepath << "\n";

            if (!choice.game.empty())
                out << "game=" << choice.game << "\n";
            break;
    }

    out.close();

    if (out.fail())
    {
        Sys_Printf("Could not write %s\n", file.c_str());
        return false;
    }

    return true;
}

bool buildHasD3xp()
{
#ifdef DHEWM3_HAS_D3XP
    return true;
#else
    return false;
#endif
}

bool saveFolder(const Check& check, bool useD3xp)
{
    auto choice = Choice {};
    choice.kind = Choice::Kind::folder;
    choice.basepath = check.root;

    if (useD3xp && check.hasD3xp && buildHasD3xp())
        choice.game = "d3xp";

    return save(choice);
}

std::vector<std::string> startupArguments()
{
    auto choice = load();

#ifndef __EMSCRIPTEN__
    if (choice.kind == Choice::Kind::none)
    {
        for (const auto& place: usualInstalls())
        {
            const auto check = checkFolder(place);

            if (!check.ok)
                continue;

            Sys_Printf("Found Doom 3 in %s\n", check.root.c_str());
            saveFolder(check);
            choice = load();
            break;
        }
    }
#endif

    if (choice.kind != Choice::Kind::folder)
        return {};

    // Checked again on every start: a drive that is not mounted today, or a
    // copy moved away, is not handed to the engine - the demo is used instead.
    const auto check = checkFolder(choice.basepath);

    if (!check.ok)
    {
        Sys_Printf("The saved Doom 3 folder %s is no good today (%s); not using it\n",
                   choice.basepath.c_str(),
                   check.problem.c_str());
        return {};
    }

    auto arguments = std::vector<std::string> {"+set", "fs_basepath", check.root};

    if (choice.game == "d3xp" && check.hasD3xp && buildHasD3xp())
    {
        arguments.push_back("+set");
        arguments.push_back("fs_game");
        arguments.push_back("d3xp");
    }

    return arguments;
}

void pick(std::function<void(const Picked&)> done)
{
    auto options = eacp::Apps::FilePickerOptions {};
    options.title = "Choose your Doom 3 folder (the one with base in it)";

#if defined(__APPLE__)
    options.initialDirectory = "/Applications";
#endif

    eacp::Apps::chooseDirectoryAsync(
        options,
        [done = std::move(done)](const std::optional<std::string>& path)
        {
            auto picked = Picked {};

            if (!path)
                picked.cancelled = true;
            else
                picked.check = checkFolder(*path);

            done(picked);
        });
}

void restart()
{
#if !defined(__EMSCRIPTEN__)
    static auto registered = false;

    if (!registered)
    {
        registered = true;
        std::atexit(relaunchOnExit);
    }

    restartWanted = true;

    if (common->IsInitialized())
        cmdSystem->BufferCommandText(CMD_EXEC_APPEND, "quit\n");
    else
        exit(0);
#endif
}

void waitForRestartingCopy()
{
#if defined(_WIN32)
    wchar_t value[32] = {};

    if (GetEnvironmentVariableW(restartingCopyVariable, value, 32) == 0)
        return;

    // Not handed on to whatever this copy starts.
    SetEnvironmentVariableW(restartingCopyVariable, nullptr);

    const auto pid = (DWORD) std::wcstoul(value, nullptr, 10);

    if (auto* previous = OpenProcess(SYNCHRONIZE, FALSE, pid))
    {
        // It is on its way out already (relaunchOnExit runs in its exit).
        WaitForSingleObject(previous, 10000);
        CloseHandle(previous);
    }
#endif
}

void setSource(Source source)
{
    currentSource = source;
}

Source source()
{
    return currentSource;
}
} // namespace dhewm3::GameData

/*
===============================================================================

	The Sys_ side (sys_public.h): what the menus show and do.

===============================================================================
*/

using namespace dhewm3;

const char* Sys_GameDataDescription( void ) {
	const char* game = cvarSystem->GetCVarString( "fs_game" );

	if ( idStr::Icmp( game, "demo" ) == 0 ) {
		return "Doom 3 demo";
	}
	if ( idStr::Icmp( game, "d3xp" ) == 0 ) {
		return "Doom 3: Resurrection of Evil";
	}
	if ( game[0] != '\0' ) {
		return va( "Doom 3 (mod: %s)", game );
	}
	return "Doom 3";
}

#ifndef __EMSCRIPTEN__

bool Sys_CanChooseGameData( idStr &whyNot ) {
	whyNot.Clear();
	return true;
}

void Sys_ChooseGameData( void ) {
	GameData::pick( []( const GameData::Picked& picked ) {
		if ( picked.cancelled ) {
#ifdef __linux__
			// eacp has no folder chooser on Linux yet, which looks the same
			// as a cancel from here.
			D3::ImGuiHooks::ShowWarningOverlay( "No folder was chosen. If no folder dialog appeared, quit and start "
				"dhewm3 with +set fs_basepath <your Doom 3 folder> instead." );
#endif
			return;
		}

		if ( !picked.check.ok ) {
			common->Printf( "Game data: %s\n", picked.check.problem.c_str() );
			D3::ImGuiHooks::ShowWarningOverlay( va( "That folder is not Doom 3: %s", picked.check.problem.c_str() ) );
			return;
		}

		common->Printf( "Game data: using Doom 3 in %s; restarting\n", picked.check.root.c_str() );
		GameData::saveFolder( picked.check );
		GameData::restart();
	} );
}

bool Sys_CanSwitchGameData( const char* to ) {
	if ( idStr::Icmp( to, "demo" ) == 0 ) {
		// only a choice this file made can be undone by it
		return GameData::source() == GameData::Source::saved;
	}

	if ( GameData::source() != GameData::Source::saved || !GameData::buildHasD3xp() ) {
		return false;
	}

	// asked every frame the menu is drawn, and what is on disk does not change
	// under a running game: looked at once
	static int savedHasD3xp = -1;
	if ( savedHasD3xp < 0 ) {
		const GameData::Choice choice = GameData::load();
		savedHasD3xp = choice.kind == GameData::Choice::Kind::folder && GameData::checkFolder( choice.basepath ).hasD3xp;
	}
	if ( !savedHasD3xp ) {
		return false;
	}

	const bool runningD3xp = idStr::Icmp( cvarSystem->GetCVarString( "fs_game" ), "d3xp" ) == 0;
	if ( idStr::Icmp( to, "d3xp" ) == 0 ) {
		return !runningD3xp;
	}
	if ( idStr::Icmp( to, "base" ) == 0 ) {
		return runningD3xp;
	}
	return false;
}

void Sys_SwitchGameData( const char* to ) {
	if ( !Sys_CanSwitchGameData( to ) ) {
		return;
	}

	if ( idStr::Icmp( to, "demo" ) == 0 ) {
		GameData::Choice choice;
		choice.kind = GameData::Choice::Kind::demo;
		GameData::save( choice );
	} else {
		GameData::Choice choice = GameData::load();
		choice.game = idStr::Icmp( to, "d3xp" ) == 0 ? "d3xp" : "";
		GameData::save( choice );
	}

	common->Printf( "Game data: switching to %s; restarting\n", to );
	GameData::restart();
}

#endif // !__EMSCRIPTEN__
