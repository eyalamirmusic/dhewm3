/*
===========================================================================

dhewm 3 on eacp - the event queue and the input layer.

sys/events.cpp was 1928 lines of SDL, and step 5 deleted it. This is what
replaced it: the same queue, the same Sys_* surface, and the same rules for
turning a physical key into one of Doom 3's keyNum_t - with eacp as the producer
instead of SDL_PollEvent: the view's callbacks, and in game eacp's GameInput.
Input.h says which feed carries what, and the one rule that keeps the two from
delivering a key twice.

The queue is here rather than in the view because that is where it already was:
sys/events.cpp:909 pushed console lines into SDL's own event queue as
SDL_USEREVENT and read them back out in Sys_GetEvent, because the engine polls
for events and the terminal reader hands them over. The keyboard and the mouse
arrive as callbacks and want the same treatment.

===========================================================================
*/

#include "Input.h"
#include "ImGuiBackend.h"
#include "View.h"

#include <eacp/Graphics/Input/GameInput.h>
#include <eacp/Graphics/Window/Display.h>
#include <eacp/Graphics/Window/Window.h>

#include <bitset>
#include <cmath>
#include <string>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#include "Touch.h"

// The touch controls' entry points are exported to the page's JavaScript on the
// web; on iOS they are called from C++ (sys/ios/TouchOverlay.mm) and need no
// marker, and on a desktop they are compiled but nothing calls them.
#ifndef EMSCRIPTEN_KEEPALIVE
#define EMSCRIPTEN_KEEPALIVE
#endif

#include "sys/platform.h"
#include "idlib/containers/List.h"
#include "idlib/Heap.h"
#include "idlib/Str.h"
#include "framework/Common.h"
#include "framework/Console.h"
#include "framework/CmdSystem.h"
#include "framework/KeyInput.h"
#include "framework/Session_local.h"
#include "renderer/tr_local.h"
#include "sys/sys_public.h"
#include "sys/sys_imgui.h"

namespace KeyCode = eacp::Graphics::KeyCode;

using eacp::Graphics::Keyboard;
using eacp::Graphics::KeyEvent;
using eacp::Graphics::ModifierKeys;
using eacp::Graphics::MouseButton;
using eacp::Graphics::MouseEvent;

/*
================================================================================

    cvars

    The three the SDL layer owns that are about input rather than about SDL.
    in_grabKeyboard is deliberately not among them: it asks SDL to take the
    whole keyboard away from the OS so that Alt-Tab reaches the game, and eacp
    has no equivalent - a cvar that silently does nothing is worse than one
    that is absent, because the settings menu would still offer it.

================================================================================
*/

// Not static: idCmdSystem::ArgCompletion_String<_in_kbdNames> takes its address.
const char* _in_kbdNames[] = {"auto",
                              "english",
                              "french",
                              "german",
                              "italian",
                              "spanish",
                              "turkish",
                              "norwegian",
                              "brazilian",
                              nullptr};

static idCVar in_kbd("in_kbd",
                     _in_kbdNames[0],
                     CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_NOCHEAT,
                     "keyboard layout",
                     _in_kbdNames,
                     idCmdSystem::ArgCompletion_String<_in_kbdNames>);

static idCVar in_ignoreConsoleKey("in_ignoreConsoleKey",
                                  "0",
                                  CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_NOCHEAT | CVAR_BOOL,
                                  "Console only opens with Shift+Esc, not ` or ^ etc");

static idCVar in_nograb("in_nograb",
                        "0",
                        CVAR_SYSTEM | CVAR_NOCHEAT,
                        "prevents input grabbing");

// What reaches the engine and through which feed (Input.h): every key and
// button press and release, and GameInput's mouse movement once a frame. The
// way to see on a given machine that GameInput is the one delivering - its
// backend name is printed whenever it changes, debug or not.
static idCVar in_debugInput("in_debugInput",
                            "0",
                            CVAR_SYSTEM | CVAR_BOOL | CVAR_NOCHEAT,
                            "print each key and mouse button event and the feed it came from");

// Which names the pad's buttons are given (Sys_GetLocalizedJoyKeyName), and so
// what the settings menu and the bindings show. -1 follows the controller
// family eacp reports for the pad that connected last.
idCVar joy_gamepadLayout(
    "joy_gamepadLayout",
    "-1",
    CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_NOCHEAT | CVAR_INTEGER,
    "Button layout of gamepad. -1: auto, 0: XBox-style, 1: Nintendo-style, "
    "2: PS4/5-style, 3: PS2/3-style",
    idCmdSystem::ArgCompletion_Integer<-1, 3>);

extern idCVar in_useGamepad; // framework/UsercmdGen.cpp
extern idCVar joy_deadZone;  // ditto

/*
================================================================================

    the queue

    Produced and consumed on the main thread only: eacp delivers input on the
    loop thread and idCommonLocal::Frame runs there too, so this needs no lock.
    Sys_ConsoleInput is not an exception - the terminal is read by
    Sys_GenerateEvents, on this thread, once a frame.

================================================================================
*/

namespace
{
constexpr auto noEvent = sysEvent_t {SE_NONE, 0, 0, 0, nullptr};

idList<sysEvent_t> eventQueue;

// What idUsercmdGen polls, as against what idEventLoop dispatches: two
// different consumers of the same physical events, and both have to be fed.
// The queue drives bindings and the GUIs, these drive the movement command.
struct KeyPoll
{
    int key = 0;
    bool state = false;
};

struct MousePoll
{
    int action = 0;
    int value = 0;
};

idList<KeyPoll> keyPolls;
idList<MousePoll> mousePolls;

// Which keys this layer believes are held. Used to release them when the
// window loses focus - macOS delivers key-up to the key window alone, so
// without this a Cmd-Tab with W down leaves the player walking forever - and,
// with keyOwners, to decide which feed a press or a release is taken from.
bool buttonStates[K_LAST_KEY] = {};

// The two producers (Input.h): the view's callbacks, and GameInput - plus,
// where a host draws them (the web and iOS), the on-screen touch controls
// (sys/web/touch.js, sys/ios/TouchOverlay.mm), which press
// what they press whatever the mode, because they are only shown in the mode
// they belong to. GameInput's gamepads are a feed of their own for the same
// reason: a pad is the same pad in a menu and in game, and nothing else
// reports its buttons, so there is no second feed to keep it from doubling.
enum class Feed : unsigned char
{
    view,
    gameInput,
    touch,
    gamepad
};

// Which feed delivered the press of each held key, and so the only feed whose
// release of it counts. Meaningful only where buttonStates is set.
Feed keyOwners[K_LAST_KEY] = {};

// Set by handleMouseGrab, read when a motion event arrives: in game the engine
// wants relative movement, in a menu it wants a position.
bool inRelativeMouseMode = false;

// Set by handleMouseGrab once a frame: whether the player is in game, with no
// menu, console or ImGui window up - which is when presses, buttons and mouse
// look are GameInput's rather than the view's.
bool inGameInputMode = false;

// Set from the window's activation callback.
bool inHasFocus = true;

void pushEvent(const sysEvent_t& event)
{
    eventQueue.Append(event);
}

void pushKeyEvent(int key, bool down)
{
    auto event = sysEvent_t {};

    event.evType = SE_KEY;
    event.evValue = key;
    event.evValue2 = down ? 1 : 0;

    pushEvent(event);

    if (key >= 0 && key < K_LAST_KEY)
        buttonStates[key] = down;

    keyPolls.Append(KeyPoll {key, down});
}

const char* feedName(Feed feed)
{
    switch (feed)
    {
        case Feed::gameInput: return "GameInput";
        case Feed::touch: return "touch";
        case Feed::gamepad: return "gamepad";
        case Feed::view: break;
    }

    return "view";
}

void debugKey(int key, bool down, Feed feed, const char* note)
{
    if (in_debugInput.GetBool())
        common->Printf("in_debugInput: %s %s from %s%s\n",
                       idKeyInput::KeyNumToString(key, false),
                       down ? "down" : "up",
                       feedName(feed),
                       note);
}

// Whether a press from this feed is the engine's in the current mode.
bool feedTakesPresses(Feed feed)
{
    return (feed == Feed::gameInput) == inGameInputMode;
}

// A press, once: a key the engine already holds is not pressed again, whichever
// feed it came from - except the view's auto-repeat of a key the view itself
// pressed, which the console's edit line needs (holding backspace or an arrow
// has to keep acting) and which GameInput never reports.
void pressKey(int key, Feed feed)
{
    if (key <= 0 || key >= K_LAST_KEY)
        return;

    if (buttonStates[key])
    {
        if (feed == Feed::view && keyOwners[key] == Feed::view)
        {
            debugKey(key, true, feed, " (repeat)");
            pushKeyEvent(key, true);
        }

        return;
    }

    debugKey(key, true, feed, "");
    keyOwners[key] = feed;
    pushKeyEvent(key, true);
}

// A release, taken only from the feed that delivered the press. Each feed sees
// both halves of every key it reports, in its own order, so pairing them per
// feed is what keeps a press and its release together - where taking whichever
// release came first could let one feed's lagging release land on the other
// feed's second press.
void releaseKey(int key, Feed feed)
{
    if (key <= 0 || key >= K_LAST_KEY)
        return;

    if (!buttonStates[key] || keyOwners[key] != feed)
        return;

    debugKey(key, false, feed, "");
    pushKeyEvent(key, false);
}

// A mouse button is a key to idEventLoop and an action to idUsercmdGen, so it
// is queued as one and polled as the other, under the same ownership rule.
void mouseButtonChanged(int key, int action, bool down, Feed feed)
{
    if (down ? (buttonStates[key] || !feedTakesPresses(feed))
             : (!buttonStates[key] || keyOwners[key] != feed))
        return;

    debugKey(key, down, feed, "");

    auto event = sysEvent_t {};

    event.evType = SE_KEY;
    event.evValue = key;
    event.evValue2 = down ? 1 : 0;

    pushEvent(event);

    buttonStates[key] = down;
    keyOwners[key] = feed;
    mousePolls.Append(MousePoll {action, down ? 1 : 0});
}

void pushCharEvent(int character)
{
    auto event = sysEvent_t {};

    event.evType = SE_CHAR;
    event.evValue = character;

    pushEvent(event);
}

void pushConsoleEvent(const char* line)
{
    auto length = strlen(line) + 1;
    auto* copy = (char*) Mem_Alloc((int) length);
    strcpy(copy, line);

    auto event = sysEvent_t {};

    event.evType = SE_CONSOLE;
    event.evPtrLength = (int) length;
    event.evPtr = copy;

    pushEvent(event);
}

/*
================================================================================

    scancodes

    Doom 3 can bind a key by physical position rather than by the character it
    prints - that is what the K_SC_* half of keyNum_t is for, and "SC_A" is what
    such a bind looks like in a config. eacp's KeyCode *is* that position (macOS
    virtual key values, which the Windows backend translates into), so this
    table is a straight renaming of the one sys/events.cpp keeps against
    SDL_Scancode.

    The entries eacp has no constant for keep their names and map to
    KeyCode::Unknown: a bind on one still parses and still round-trips through
    the config, it simply never fires - which is what SDL says too about a
    keyboard that has no such key.

================================================================================
*/

struct ScancodeName
{
    std::uint16_t keyCode = KeyCode::Unknown;
    const char* name = nullptr;
};

// scancodeNames[keynum - K_FIRST_SCANCODE] belongs to keynum. Must be kept in
// sync with the K_SC_* section of keyNum_t in framework/KeyInput.h.
constexpr ScancodeName scancodeNames[] = {

#define D3_SC_MAPPING(KC, X) {KeyCode::KC, "SC_" #X}
#define D3_SC_UNMAPPED(X) {KeyCode::Unknown, "SC_" #X}

    D3_SC_MAPPING(A, A),
    D3_SC_MAPPING(B, B),
    D3_SC_MAPPING(C, C),
    D3_SC_MAPPING(D, D),
    D3_SC_MAPPING(E, E),
    D3_SC_MAPPING(F, F),
    D3_SC_MAPPING(G, G),
    D3_SC_MAPPING(H, H),
    D3_SC_MAPPING(I, I),
    D3_SC_MAPPING(J, J),
    D3_SC_MAPPING(K, K),
    D3_SC_MAPPING(L, L),
    D3_SC_MAPPING(M, M),
    D3_SC_MAPPING(N, N),
    D3_SC_MAPPING(O, O),
    D3_SC_MAPPING(P, P),
    D3_SC_MAPPING(Q, Q),
    D3_SC_MAPPING(R, R),
    D3_SC_MAPPING(S, S),
    D3_SC_MAPPING(T, T),
    D3_SC_MAPPING(U, U),
    D3_SC_MAPPING(V, V),
    D3_SC_MAPPING(W, W),
    D3_SC_MAPPING(X, X),
    D3_SC_MAPPING(Y, Y),
    D3_SC_MAPPING(Z, Z),

    // The digit row, return, escape, backspace, tab and space are left out on
    // purpose: they are already answered as keys, above the scancode fallback.
    D3_SC_MAPPING(Minus, MINUS),
    D3_SC_MAPPING(Equals, EQUALS),
    D3_SC_MAPPING(LeftBracket, LEFTBRACKET),
    D3_SC_MAPPING(RightBracket, RIGHTBRACKET),
    D3_SC_MAPPING(Backslash, BACKSLASH),
    D3_SC_UNMAPPED(NONUSHASH),
    D3_SC_MAPPING(Semicolon, SEMICOLON),
    D3_SC_MAPPING(Quote, APOSTROPHE),
    D3_SC_MAPPING(Grave, GRAVE),
    D3_SC_MAPPING(Comma, COMMA),
    D3_SC_MAPPING(Period, PERIOD),
    D3_SC_MAPPING(Slash, SLASH),

    // The keypad is left out for the same reason as the digit row.
    D3_SC_UNMAPPED(NONUSBACKSLASH),
    D3_SC_UNMAPPED(INTERNATIONAL1), // used on Asian keyboards, see the USB doc
    D3_SC_UNMAPPED(INTERNATIONAL2),
    D3_SC_UNMAPPED(INTERNATIONAL3), // Yen
    D3_SC_UNMAPPED(INTERNATIONAL4),
    D3_SC_UNMAPPED(INTERNATIONAL5),
    D3_SC_UNMAPPED(INTERNATIONAL6),
    D3_SC_UNMAPPED(INTERNATIONAL7),
    D3_SC_UNMAPPED(INTERNATIONAL8),
    D3_SC_UNMAPPED(INTERNATIONAL9),
    D3_SC_UNMAPPED(THOUSANDSSEPARATOR),
    D3_SC_UNMAPPED(DECIMALSEPARATOR),
    D3_SC_UNMAPPED(CURRENCYUNIT),
    D3_SC_UNMAPPED(CURRENCYSUBUNIT)

#undef D3_SC_UNMAPPED
#undef D3_SC_MAPPING
};

static_assert(std::size(scancodeNames) == K_NUM_SCANCODES,
              "scancodeNames needs one entry per K_SC_* keynum, in that order");

int scancodeKeynumFor(std::uint16_t keyCode)
{
    if (keyCode == KeyCode::Unknown)
        return 0;

    for (int index = 0; index < K_NUM_SCANCODES; ++index)
        if (scancodeNames[index].keyCode == keyCode)
            return index + K_FIRST_SCANCODE;

    return 0;
}

/*
================================================================================

    the key table

    Doom 3's keyNum_t is mostly ASCII: a letter key *is* its lowercase
    character, which is why the stock config binds "w" and "a" rather than
    anything positional. So the identity of a printable key is the character it
    prints under the current layout, and that is what sys/events.cpp asks SDL
    for (SDL_GetKeyFromScancode, by way of the event's keycode).

    Reproduced here rather than replaced by a fixed US-positional table, and the
    reason is worth writing down, because the PureDOOM port did the opposite and
    had a good reason for it.

    Its rule was "never resolve a key by the character the *event* carries", and
    the reason was key up, not layout: the Windows backend fills in
    KeyEvent::characters on key down alone, so a down and its up would resolve
    differently and the engine would never clear the key - the player runs into
    a wall forever. That argument does not reach this table, because nothing
    here reads the event. The positional KeyCode is translated through the
    layout by Keyboard::keyCodeToCharacter, which is a pure function of the
    code: the same answer on the down and on the up, whatever the event carried.

    What that buys is that this build behaves like the one it is being measured
    against, on every layout rather than only on US - a German keyboard binds
    what dhewm3 says it binds - and that the K_SC_* half of keyNum_t, Doom 3's
    own answer to positional binding, keeps meaning what it means everywhere
    else.

    *Windows will need one fix before it can honour this.* eacp's
    Keyboard::keyCodeToCharacter calls ToUnicode with the live GetKeyboardState
    there, so it folds in whatever modifiers are held at the moment it is asked,
    where the macOS implementation translates with no modifiers at all. Holding
    Shift would turn ';' into ':' between a key's down and its up - exactly the
    asymmetry PureDOOM was avoiding, reached by a different road. The two
    backends disagree and one of them is wrong, so it is an eacp bug rather than
    a constraint to design around, and it is filed as a gap for the Windows host
    pass (plan.md §5, gap 16).

================================================================================
*/

// The character a physical key prints with no modifiers, as a Doom 3 keynum, or
// 0 for a key that prints nothing this layout can name.
int keynumByLayout(std::uint16_t keyCode)
{
    const auto characters = Keyboard::keyCodeToCharacter(keyCode);

    // Anything longer is a dead key or a ligature, and anything outside
    // printable ASCII is a character Doom 3 cannot bind by name. Both fall
    // through to K_SC_*, which is what SDL does with them too.
    if (characters.size() != 1)
        return 0;

    auto character = (unsigned char) characters.front();

    if (character < ' ' || character > '~')
        return 0;

    // SDL_GetKeyFromScancode reports letters lowercased and Doom 3's keynums
    // are the lowercase values. UCKeyTranslate agrees on macOS; the Windows
    // backend does not always (see above), so this is not redundant.
    if (character >= 'A' && character <= 'Z')
        character += 'a' - 'A';

    return character;
}

int keynumFor(std::uint16_t keyCode)
{
    // Keys whose meaning is their position and never their character. Doom 3
    // names every one of these in a config ("ENTER", "PGDN", "KP_HOME"), so a
    // layout cannot be given a say in them.
    switch (keyCode)
    {
        case KeyCode::Tab: return K_TAB;
        case KeyCode::Return: return K_ENTER;
        case KeyCode::Escape: return K_ESCAPE;
        case KeyCode::Space: return K_SPACE;

        // eacp names the key by what it does rather than by what the platform
        // calls it: Delete is backspace, ForwardDelete is the other one.
        case KeyCode::Delete: return K_BACKSPACE;
        case KeyCode::ForwardDelete: return K_DEL;
        case KeyCode::CapsLock: return K_CAPSLOCK;

        // The modifiers as keys, left and right apart, the way sys/events.cpp
        // named SDL's. Only GameInput delivers these on macOS - GCKeyboard
        // reports them as HID keys - and the view's callbacks never do, which
        // is what syncModifiers is for (plan.md §5, gap 9).
        case KeyCode::Shift: return K_SHIFT;
        case KeyCode::RightShift: return K_RIGHT_SHIFT;
        case KeyCode::Control: return K_CTRL;
        case KeyCode::RightControl: return K_RIGHT_CTRL;
        case KeyCode::Option: return K_ALT;
        case KeyCode::RightOption: return K_RIGHT_ALT;
        case KeyCode::Command: return K_LWIN;
        case KeyCode::RightCommand: return K_RWIN;

        case KeyCode::UpArrow: return K_UPARROW;
        case KeyCode::DownArrow: return K_DOWNARROW;
        case KeyCode::LeftArrow: return K_LEFTARROW;
        case KeyCode::RightArrow: return K_RIGHTARROW;

        case KeyCode::PageUp: return K_PGUP;
        case KeyCode::PageDown: return K_PGDN;
        case KeyCode::Home: return K_HOME;
        case KeyCode::End: return K_END;

        case KeyCode::F1: return K_F1;
        case KeyCode::F2: return K_F2;
        case KeyCode::F3: return K_F3;
        case KeyCode::F4: return K_F4;
        case KeyCode::F5: return K_F5;
        case KeyCode::F6: return K_F6;
        case KeyCode::F7: return K_F7;
        case KeyCode::F8: return K_F8;
        case KeyCode::F9: return K_F9;
        case KeyCode::F10: return K_F10;
        case KeyCode::F11: return K_F11;
        case KeyCode::F12: return K_F12;

        // The keypad follows the labels on the keys rather than the digits,
        // which is what SDL does too: SDLK_KP_7 is K_KP_HOME.
        case KeyCode::Keypad0: return K_KP_INS;
        case KeyCode::Keypad1: return K_KP_END;
        case KeyCode::Keypad2: return K_KP_DOWNARROW;
        case KeyCode::Keypad3: return K_KP_PGDN;
        case KeyCode::Keypad4: return K_KP_LEFTARROW;
        case KeyCode::Keypad5: return K_KP_5;
        case KeyCode::Keypad6: return K_KP_RIGHTARROW;
        case KeyCode::Keypad7: return K_KP_HOME;
        case KeyCode::Keypad8: return K_KP_UPARROW;
        case KeyCode::Keypad9: return K_KP_PGUP;
        case KeyCode::KeypadDecimal: return K_KP_DEL;
        case KeyCode::KeypadEnter: return K_KP_ENTER;
        case KeyCode::KeypadPlus: return K_KP_PLUS;
        case KeyCode::KeypadMinus: return K_KP_MINUS;
        case KeyCode::KeypadMultiply: return K_KP_STAR;
        case KeyCode::KeypadDivide: return K_KP_SLASH;
        case KeyCode::KeypadClear: return K_KP_NUMLOCK;
        case KeyCode::KeypadEquals: return K_KP_EQUALS;

        // The digit row, positionally. sys/events.cpp does the same and says
        // why: an AZERTY keyboard has no unshifted digits in that row at all,
        // so a layout-driven answer would leave the weapon keys unbindable.
        case KeyCode::Num0: return '0';
        case KeyCode::Num1: return '1';
        case KeyCode::Num2: return '2';
        case KeyCode::Num3: return '3';
        case KeyCode::Num4: return '4';
        case KeyCode::Num5: return '5';
        case KeyCode::Num6: return '6';
        case KeyCode::Num7: return '7';
        case KeyCode::Num8: return '8';
        case KeyCode::Num9: return '9';

        default: break;
    }

    // The key between Esc, Tab and 1, whatever it prints. Positional for the
    // same reason as the digits: it is the console key on every layout, and on
    // most of them it is not a backtick.
    if (keyCode == KeyCode::Grave && !in_ignoreConsoleKey.GetBool())
        return K_CONSOLE;

    if (auto key = keynumByLayout(keyCode))
        return key;

    // A key that prints nothing this layout can name. Doom 3 can still bind it
    // by position.
    return scancodeKeynumFor(keyCode);
}

/*
================================================================================

    the console key

    Sys_GetConsoleKey answers the *character* the key between Esc, Tab and 1
    prints, which the console uses to know not to type itself into the input
    line. keynumFor above already turns that key into K_CONSOLE by position;
    this is the other half, and it needs the layout.

================================================================================
*/

struct ConsoleKeyMapping
{
    const char* langName;
    unsigned char key;
    unsigned char keyShifted;
};

ConsoleKeyMapping consoleKeyMappings[] = {
    {"auto", 0, 0}, // special case: filled in from the current layout
    {"english", '`', '~'},
    {"french", '<', '>'},
    {"german", '^', 176}, // °
    {"italian", '\\', '|'},
    {"spanish", 186, 170}, // º ª
    {"turkish", '"', 233}, // é
    {"norwegian", 124, 167}, // | §
    {"brazilian", '\'', '"'},
};

int consoleKeyMappingIdx = 0;

// Whether the layout has been looked at yet.
//
// Needed because Sys_InitInput, which is where this would otherwise be settled,
// is called from inside R_InitOpenGL (renderer/RenderSystem_init.cpp:822) -
// "input and sound systems need to be tied to the new window". With
// com_skipRenderer 1 that function is never reached, so until the renderer
// lands nothing calls it and the console key would answer 0 for the whole run.
//
// Lazily rather than from a second init path in the view, because the
// dependency is worth removing rather than working around: what the console key
// prints is a property of the keyboard layout and has nothing to do with
// whether a window has a GL context.
bool consoleKeyMappingReady = false;

// What the console key prints under the current layout, as a "High ASCII" char,
// or 0 if it prints nothing that can be one.
unsigned char layoutConsoleKeyChar()
{
    const auto characters = Keyboard::keyCodeToCharacter(KeyCode::Grave);

    if (characters.empty())
        return 0;

    char iso[8];

    if (D3_UTF8toISO8859_1(characters.c_str(), iso, sizeof(iso)) == nullptr)
        return 0;

    // One character, or it is not something the console can compare against.
    if (iso[0] == '\0' || iso[1] != '\0')
        return 0;

    return (unsigned char) iso[0];
}

void initConsoleKeyMapping()
{
    const auto count = (int) std::size(consoleKeyMappings);

    auto lang = idStr(in_kbd.GetString());

    consoleKeyMappingIdx = 0;
    consoleKeyMappings[0].key = 0;
    consoleKeyMappingReady = true;

    if (lang.Length() != 0 && lang.Icmp("auto") != 0)
    {
        for (int i = 1; i < count; ++i)
        {
            if (lang.Icmp(consoleKeyMappings[i].langName) != 0)
                continue;

            consoleKeyMappingIdx = i;

            auto keyChar = layoutConsoleKeyChar();

            if (keyChar != 0 && keyChar != consoleKeyMappings[i].key)
                common->Warning("in_kbd is set to \"%s\", but the actual character "
                                "of the 'console key' is %c (%d), not %c (%d), so "
                                "this might not work that well..\n",
                                lang.c_str(),
                                keyChar,
                                keyChar,
                                consoleKeyMappings[i].key,
                                consoleKeyMappings[i].key);
            break;
        }

        return;
    }

    auto keyChar = layoutConsoleKeyChar();

    if (keyChar == 0)
        return;

    for (int i = 1; i < count; ++i)
    {
        if (consoleKeyMappings[i].key == keyChar)
        {
            consoleKeyMappingIdx = i;
            common->Printf("Detected keyboard layout as \"%s\"\n",
                           consoleKeyMappings[i].langName);
            return;
        }
    }

    // Not one of the layouts named above. No shifted variant either: a layout
    // can say what a key prints, not what it prints with shift held.
    consoleKeyMappings[0].key = keyChar;
}
} // namespace

/*
================================================================================

    the producers - eacp's callbacks, arriving from View

================================================================================
*/

namespace dhewm3
{
namespace Input
{
namespace
{
View* activeView = nullptr;
eacp::Graphics::GameInput* gameInput = nullptr;

// What is left of a movement too small to be a whole pixel. Kept rather than
// dropped because a slow, deliberate turn is made of exactly those: the
// engine's events are integers, and truncating each one on its own would make
// the mouse stop answering below some speed.
float mouseRemainderX = 0.0f;
float mouseRemainderY = 0.0f;

// The same, for the wheel. A notched wheel reports whole lines, but a trackpad
// reports fractions of a point, and Doom 3's wheel is a key: it has to be
// gathered into discrete presses before it can be one.
float wheelRemainder = 0.0f;

ModifierKeys heldModifiers;

// Nothing may reach the engine before common->Init has run: the window is up
// from before Apps::run's loop starts, the engine is not started until the
// first refresh, and the key table reads cvars that do not exist in that gap.
bool engineWantsInput()
{
    return common != nullptr && common->IsInitialized();
}

// Whether GameInput is reading the keyboard through GameController rather than
// through the window's own events. Only then are the modifiers keys on macOS;
// otherwise GameInput sees what the view sees, which has no modifier keys, and
// syncModifiers has to press them in game too.
//
// Read off backendName() because GameInput keeps the question itself private
// (plan.md §5, gap 30).
bool gameInputDeliversKeys()
{
    if (gameInput == nullptr)
        return false;

    const auto name = gameInput->backendName();

    return name == "GameController" || name == "GameController keys, window mouse";
}

// Relative movement, from either feed, into the engine's integers.
void relativeMotion(float x, float y)
{
    // Kept rather than dropped, for the reason the remainders above say.
    mouseRemainderX += x;
    mouseRemainderY += y;

    auto dx = (int) mouseRemainderX;
    auto dy = (int) mouseRemainderY;

    mouseRemainderX -= (float) dx;
    mouseRemainderY -= (float) dy;

    if (dx == 0 && dy == 0)
        return;

    auto sysEvent = sysEvent_t {};

    sysEvent.evType = SE_MOUSE;
    sysEvent.evValue = dx;
    sysEvent.evValue2 = dy;

    pushEvent(sysEvent);

    mousePolls.Append(MousePoll {M_DELTAX, dx});
    mousePolls.Append(MousePoll {M_DELTAY, dy});
}
} // namespace

void setView(View* view)
{
    activeView = view;
}

View* getView()
{
    return activeView;
}

void setGameInput(eacp::Graphics::GameInput* input)
{
    gameInput = input;
}

eacp::Graphics::GameInput* getGameInput()
{
    return gameInput;
}

/*
    The settings menu gets first refusal on every one of the four producers
    below, and what it consumes the engine never sees.

    That is where sys/events.cpp put the same decision - `if
    (D3::ImGuiHooks::ProcessEvent(&ev)) continue;` at the head of its poll loop -
    and it is the right place for the same reason: an event the menu has used is
    not an event the game missed, it is an event that was addressed to the menu.
    What is different is only the shape. SDL had one tagged union and so one
    function; eacp has four typed callbacks, so the question is asked four times,
    and ImGuiBackend.h says what the answer depends on.
*/

void keyEvent(const KeyEvent& event, bool down)
{
    if (!engineWantsInput())
        return;

    if (in_debugInput.GetBool())
        common->Printf("in_debugInput: view key 0x%x %s%s\n",
                       (int) event.keyCode,
                       down ? "down" : "up",
                       inGameInputMode ? " (in game: the key is GameInput's)" : "");

    if (ImGuiBackend::keyEvent(event, down))
        return;

    // Before the key itself, so the modifier's own down lands ahead of what it
    // modifies. Every event carries the modifier state that was live when the
    // platform made it, and reading it here is what makes a tap of Shift or
    // Ctrl reliable: the once-a-frame poll in View::update can miss one
    // entirely - pressed and released between two refreshes, it never differs
    // from the state the poll last saw.
    syncModifiers(event.modifiers);

    auto key = keynumFor(event.keyCode);

    if (key == 0)
    {
        if (down)
            common->Warning("unmapped key, eacp KeyCode %d (0x%x)",
                            (int) event.keyCode,
                            (int) event.keyCode);
        return;
    }

    // In game the key itself is GameInput's, and only the text below is this
    // feed's. pressKey still passes the view's auto-repeat of a key the view
    // pressed, whatever the mode: a backspace held while the console closes
    // keeps repeating into nothing, as it did before.
    if (!down)
        releaseKey(key, Feed::view);
    else if (feedTakesPresses(Feed::view) || buttonStates[key])
        pressKey(key, Feed::view);

    if (!down)
        return;

    // SE_CHAR is what the console and the GUI text fields read, and it answers
    // a different question from SE_KEY: which character was typed, not which
    // key was pressed. SDL answers it with a separate SDL_TEXTINPUT event; eacp
    // puts the composed text on the key event itself.

    // sys/events.cpp sends this one too, and the edit field needs it: backspace
    // composes to no text, so it would otherwise never reach CharEvent.
    if (key == K_BACKSPACE)
    {
        pushCharEvent(K_BACKSPACE);
        return;
    }

    // Command is macOS's shortcut modifier, and a shortcut is not typing.
    // Control needs no such test: a control combination composes to a control
    // character, which the printable test below drops.
    if (event.modifiers.command || event.characters.empty())
        return;

    char iso[32];

    if (D3_UTF8toISO8859_1(event.characters.c_str(), iso, sizeof(iso)) == nullptr)
        return;

    for (const char* c = iso; *c != '\0'; ++c)
    {
        auto character = (unsigned char) *c;

        // Printable ISO-8859-1 only, which is what drops the rest of what macOS
        // puts in `characters`: Return arrives as "\r", Escape as "\x1b", and
        // the arrows and function keys as private-use characters that
        // D3_UTF8toISO8859_1 has already skipped.
        auto printable =
            character >= ' ' && character != 127 && (character < 0x80 || character >= 0xA0);

        if (printable)
            pushCharEvent(character);
    }
}

void mouseButton(const MouseEvent& event, bool down)
{
    if (!engineWantsInput())
        return;

    if (ImGuiBackend::mouseButton(event, down))
        return;

    // Same reason as in keyEvent: a Ctrl-click has to reach the engine as Ctrl
    // and then the button, in that order.
    syncModifiers(event.modifiers);

    auto key = 0;
    auto action = 0;

    switch (event.button)
    {
        case MouseButton::Left:
            key = K_MOUSE1;
            action = M_ACTION1;
            break;
        case MouseButton::Right:
            key = K_MOUSE2;
            action = M_ACTION2;
            break;
        case MouseButton::Middle:
            key = K_MOUSE3;
            action = M_ACTION3;
            break;
        default:
            // Doom 3 binds up to eight mouse buttons and eacp reports every one
            // past the third as an undifferentiated `Other`, so there is
            // nothing to bind them to (plan.md §5, gap 15). GameInput's
            // GCMouse feed does name the fourth; see drainGameInput.
            return;
    }

    // In game a press is GameInput's; out of it, this feed's - and only this
    // feed can order a click after the SE_MOUSE_ABS that says where it landed.
    mouseButtonChanged(key, action, down, Feed::view);
}

void mouseMotion(const MouseEvent& event)
{
    if (!engineWantsInput())
        return;

    if (ImGuiBackend::mouseMotion(event))
        return;

    // Mouse look in game is GameInput's: GCMouse's own deltas where it has a
    // mouse, and the very rawDelta below where it does not.
    if (inGameInputMode)
        return;

    if (!inRelativeMouseMode)
    {
        // A position, in points and top-left origin: eacp's backing views set
        // isFlipped, so this is the space glConfig.winWidth/winHeight are in,
        // which is what idUserInterface scales an absolute event by.
        //
        // Measured from the picture rather than from the window, because that is
        // what winWidth/winHeight are: the window cannot be resized to r_mode,
        // so the frame is fitted into it and there may be black either side
        // (contentRect, View.cpp). An unshifted point would put the cursor a
        // letterbox bar's width to the right of what it is over.
        const auto content = contentRect();

        auto sysEvent = sysEvent_t {};

        sysEvent.evType = SE_MOUSE_ABS;
        sysEvent.evValue = (int) (event.pos.x - content.x);
        sysEvent.evValue2 = (int) (event.pos.y - content.y);

        pushEvent(sysEvent);
        return;
    }

    // rawDelta, not delta: the device's own movement rather than the pointer's.
    // The system's acceleration curve exists so a cursor can cross a screen and
    // still land on a target; applied to a camera it makes an identical flick
    // of the hand turn a different amount depending how fast it was made. Doom 3
    // has its own `sensitivity` cvar for the scaling, so the curve is not wanted
    // twice.
    //
    // This does mean the mouse feels different from the SDL build, which takes
    // whatever relative motion SDL hands it - accelerated, on macOS. It is a
    // deliberate difference, and the only one in this file.
    //
    // Reached now only with an ImGui window open but unfocused in game, which
    // is relative mode without being GameInput's.
    relativeMotion(event.rawDelta.x, event.rawDelta.y);
}

void mouseWheel(const MouseEvent& event)
{
    if (!engineWantsInput())
        return;

    if (ImGuiBackend::mouseWheel(event))
        return;

    // A notched wheel reports whole lines and a trackpad reports points, so one
    // press of K_MWHEELUP is not the same number in the two cases. eacp says
    // which arrived; these are the thresholds that make a detent one notch and
    // a comfortable two-finger swipe a few.
    const auto notch = event.preciseScrolling ? 10.0f : 1.0f;

    wheelRemainder += event.delta.y;

    while (wheelRemainder >= notch || wheelRemainder <= -notch)
    {
        auto up = wheelRemainder > 0.0f;

        wheelRemainder -= up ? notch : -notch;

        auto sysEvent = sysEvent_t {};

        sysEvent.evType = SE_KEY;
        sysEvent.evValue = up ? K_MWHEELUP : K_MWHEELDOWN;
        sysEvent.evValue2 = 1;

        pushEvent(sysEvent);

        // And the release, which sys/events.cpp does not send. A wheel has no
        // released position to report, but idKeyInput has no notion of a key
        // that is only ever pressed: without this the wheel stays down for the
        // rest of the process, so "is any key down" answers true forever.
        sysEvent.evValue2 = 0;
        pushEvent(sysEvent);

        mousePolls.Append(MousePoll {M_DELTAZ, up ? 1 : -1});
    }
}

void mouseExited()
{
    ImGuiBackend::mouseExited();
}

void syncModifiers(const ModifierKeys& current)
{
    // The menu wants these whether or not the engine does, and unconditionally
    // rather than as something to consume: a modifier is state rather than an
    // event, so there is nothing for the game to be denied. What the game is
    // denied is the *key* it modifies, which keyEvent above decides.
    ImGuiBackend::syncModifiers(current);

    if (!engineWantsInput())
    {
        heldModifiers = current;
        return;
    }

    struct Change
    {
        bool held;
        bool wasHeld;
        int key;
    };

    const Change changes[] = {
        {current.shift, heldModifiers.shift, K_SHIFT},
        {current.control, heldModifiers.control, K_CTRL},
        {current.alt, heldModifiers.alt, K_ALT},
        {current.command, heldModifiers.command, K_LWIN},
    };

    const auto menuTakesKeys = ImGuiBackend::capturesKeyboard();

    // Out of game these are the only modifier keys there are. In game they are
    // GameInput's whenever it reads GCKeyboard, which reports them as keys with
    // a side; only where it is falling back on the window's events - which
    // carry no modifier keys on macOS - does this still press them.
    const auto takesPresses = feedTakesPresses(Feed::view) || !gameInputDeliversKeys();

    for (const auto& change: changes)
    {
        if (change.held == change.wasHeld)
            continue;

        if (!change.held)
        {
            releaseKey(change.key, Feed::view);
            continue;
        }

        // The same rule the four producers follow: a press the menu is taking
        // is not the game's, and a release always is - so Ctrl held before the
        // menu got focus is let go of rather than firing the weapon for the
        // rest of the run. It matters here more than it looks: the stock config
        // binds Shift and Ctrl to _speed and _attack.
        if (menuTakesKeys || !takesPresses)
            continue;

        // pressKey ignores a modifier GameInput already pressed - and, unlike
        // a key event, a state change is never a repeat, so it must not
        // re-press one this feed holds either.
        if (!buttonStates[change.key])
            pressKey(change.key, Feed::view);
    }

    // One key each for Shift, Ctrl and Alt, where the SDL build tells the left
    // and the right ones apart (K_SHIFT against K_RIGHT_SHIFT). eacp's
    // ModifierKeys does not carry the side, and the stock config binds the left
    // names, so both keys act as the left one.
    heldModifiers = current;
}

void setFocus(bool hasFocus)
{
    inHasFocus = hasFocus;

    // Not consumable, and told either way: the menu has its own keys to let go
    // of, for the same reason the engine does.
    ImGuiBackend::setFocus(hasFocus);

    if (hasFocus || !engineWantsInput())
        return;

    // Release everything. macOS delivers key-up to the key window alone, so a
    // key held across a Cmd-Tab is never released by the platform and the
    // player keeps walking. The modifiers go with them: they are polled from
    // the window, which stops being asked while it is not key. GameInput
    // releases its own on the same notification, and those releases find
    // nothing held when they are drained.
    for (auto key = 0; key < K_LAST_KEY; ++key)
    {
        if (buttonStates[key])
        {
            debugKey(key, false, keyOwners[key], " (focus lost)");
            pushKeyEvent(key, false);
        }
    }

    heldModifiers = ModifierKeys {};
    mouseRemainderX = mouseRemainderY = wheelRemainder = 0.0f;
}
} // namespace Input
} // namespace dhewm3

/*
================================================================================

    the grab

    GLimp_GrabInput is implemented here rather than in sys/eacp/GLimp.cpp, and
    it belongs here: it is the input layer's, and the only reason it sits in
    sys/glimp.cpp in the SDL build is that SDL's grab calls need the window
    handle that file owns. Here the window belongs to the view, which this file
    already tracks.

================================================================================
*/

void GLimp_GrabInput(int flags)
{
    auto* view = dhewm3::Input::getView();

    if (view == nullptr)
        return;

    auto* window = view->getWindow();

    if (window == nullptr)
        return;

    // One call answers three of the four flags together: eacp's mouse lock
    // hides the cursor, pins it in place and streams relative motion, which is
    // GRAB_HIDECURSOR | GRAB_GRABMOUSE | GRAB_RELATIVEMOUSE as one decision.
    // Relative is the bit that means it, and the engine never asks for the
    // other two without it.
    //
    // What has no answer is the reverse: an open menu wants the cursor hidden
    // while the pointer stays free, because Doom 3 draws its own. eacp can hide
    // the pointer only by locking it, so the system arrow shows through the
    // menus (plan.md §5, gap 14).
    //
    // GRAB_ENABLETEXTINPUT has nothing to do either, and needs nothing: it
    // exists because SDL will not deliver text events until it is asked to, and
    // eacp puts the characters on every key event.
    const auto locked = (flags & GRAB_RELATIVEMOUSE) != 0;

#ifdef __EMSCRIPTEN__
    // The page (sys/web/index.html) has to know whether the engine still wants
    // the pointer, which it cannot tell from the lock itself: the browser drops
    // the lock on Escape, and eacp then has nothing to exit when a menu opens.
    // Told on each change, so the page re-locks on a click only in game, and
    // turns a lock lost to Escape into the Escape the browser kept for itself.
    static auto told = -1;

    if (told != (locked ? 1 : 0))
    {
        told = locked ? 1 : 0;
        EM_ASM(
            {
                if (typeof Module['dhewm3PointerLockWanted'] === 'function')
                    Module['dhewm3PointerLockWanted']($0 !== 0);
            },
            told);
    }
#endif

    window->setMouseLocked(locked);
}

// Transcribed from sys/events.cpp, minus the parts that were SDL's. The engine
// never asks for the mouse; it describes what it is showing, and this decides.
static void handleMouseGrab()
{
    // The defaults for when the window does *not* have focus: don't grab in any
    // way.
    auto showCursor = true;
    auto grabMouse = false;
    auto relativeMouse = false;
    auto enableTextInput = false;

    const auto imguiHasFocus = D3::ImGuiHooks::ShouldShowCursor();

    // If com_editorActive, release everything, just like when we have no focus.
    if (inHasFocus && !com_editorActive && !imguiHasFocus)
    {
        // Note: this generally handles fullscreen menus, but not the PDA, which
        // is an ugly hack in game code that does not go through
        // sessLocal.guiActive - so the PDA keeps using relative mouse events to
        // set its cursor position.
        const auto menuActive = sessLocal.GetActiveMenu() != nullptr;

        if (menuActive)
        {
            showCursor = false;
            relativeMouse = false;
            grabMouse = false;
            enableTextInput = true;
        }
        else if (console->Active())
        {
            showCursor = true;
            relativeMouse = grabMouse = false;
            enableTextInput = true;
        }
        else // in game
        {
            showCursor = false;
            grabMouse = relativeMouse = true;
        }

        inRelativeMouseMode = relativeMouse;

        // The game's feed is GameInput only while nothing but the world is on
        // screen. An ImGui window that is open but unfocused leaves the player
        // looking around, and still wants the view's events: a click on it is
        // the menu's to take, and only the view's feed passes through
        // ImGuiBackend first.
        inGameInputMode = relativeMouse && D3::ImGuiHooks::GetOpenWindowsMask() == 0;

        // With in_nograb set, inRelativeMouseMode and relativeMouse disagree on
        // purpose: don't lock the mouse, but still feed the game relative
        // events.
        if (in_nograb.GetBool())
            grabMouse = relativeMouse = false;
    }
    else
    {
        inRelativeMouseMode = false;
        inGameInputMode = false;
        enableTextInput = imguiHasFocus;
    }

    auto flags = 0;

    if (!showCursor)
        flags |= GRAB_HIDECURSOR;
    if (grabMouse)
        flags |= GRAB_GRABMOUSE;
    if (relativeMouse)
        flags |= GRAB_RELATIVEMOUSE;
    if (enableTextInput)
        flags |= GRAB_ENABLETEXTINPUT;

    GLimp_GrabInput(flags);
}

/*
===============
Sys_GrabMouseCursor

Note: grabbing is normally handled in idCommonLocal::Frame() ->
Sys_GenerateEvents() -> handleMouseGrab(). This is for releasing the mouse
before a long operation, where common->Frame() will not be called for a while.
===============
*/
void Sys_GrabMouseCursor(bool grabIt)
{
    auto flags = grabIt ? (GRAB_GRABMOUSE | GRAB_HIDECURSOR | GRAB_RELATIVEMOUSE) : 0;

    GLimp_GrabInput(flags);
}

/*
================================================================================

    gamepads

    eacp's GameInput lists every connected controller - GameController's
    extended gamepads on Apple, XInput on Windows, evdev on Linux, the
    browser's Gamepad API on the web - with fifteen buttons named by position
    (South is A on an Xbox pad, B on a Nintendo one, cross on a PlayStation
    one) and six axes. What is done with them is sys/events.cpp's, transcribed:

      - a button is an SE_KEY of its K_JOY_* key and a J_BTN_* joystick poll,
        except Start, which is Escape (it opens and closes the menu and cannot
        be bound), and Home, which is never used (it opens Steam, or the
        system's own overlay, on some systems);
      - while a cursor GUI in the world is up (the PDA, a door panel) and no
        menu is, South and North are the left mouse button instead, so the pad
        can click (Sys_SetInteractiveIngameGuiActive, below);
      - the axes are J_AXIS_* joystick polls, which idUsercmdGen moves and
        looks with past joy_deadZone, and their directions are the
        K_JOY_STICK* and K_JOY_TRIGGER* keys once pushed past half way, which
        is what the menus and the bindings see;
      - and every 16 ms the sticks are SE_JOYSTICK events, past the dead zone,
        which move Doom 3's menu cursor.

    Several pads act as one, as they did there: a button is down while any pad
    holds it, and each axis is whichever pad pushes it furthest.

    The settings menu (ImGui) is told about the buttons and the axes too, and
    gets first refusal while one of its windows has focus - ImGuiBackend's
    gamepadButton and gamepadAxes, the rule sys_imgui.cpp's ProcessEvent had.

================================================================================
*/

bool D3_IN_interactiveIngameGuiActive = false;

namespace
{
using eacp::Graphics::GameInputFrame;
using eacp::Graphics::GamepadAxis;
using eacp::Graphics::GamepadButton;
using eacp::Graphics::GamepadFamily;
using eacp::Graphics::InputEvent;
using eacp::Graphics::InputEventType;

constexpr auto numPadButtons = (int) GamepadButton::Count;
constexpr auto numPadAxes = (int) GamepadAxis::Count;

// The layouts joy_gamepadLayout names, in its order.
enum D3GamepadType
{
    D3_GAMEPAD_XINPUT,         // XBox/XInput standard, the default
    D3_GAMEPAD_NINTENDO,       // Nintendo-like (A/B and X/Y are switched)
    D3_GAMEPAD_PLAYSTATION,    // PS-like (geometric symbols instead of A/B/X/Y)
    D3_GAMEPAD_PLAYSTATION_OLD // PS2/PS3-like: the back button is "select"
};

// The layout of the pad that connected last, which is what joy_gamepadLayout
// -1 means.
D3GamepadType gamepadType = D3_GAMEPAD_XINPUT;

// A connected pad, by GameInput's id, and which of its buttons the engine has
// been told it holds.
struct Pad
{
    int id = -1;
    std::bitset<numPadButtons> held;

    // Pressed in the frame the pad connected, and so not passed on. On the web
    // that press is what made the browser list the pad at all - the player
    // waking it up, not asking to jump or to click whatever the menu cursor is
    // over - and a pad plugged in with a button down is no different. The
    // release goes with it.
    std::bitset<numPadButtons> ignored;
    bool isNew = false;
};

std::vector<Pad> pads;

// What idUsercmdGen reads for the pad (Sys_PollJoystickInputEvents): the
// button edges in order, as J_BTN_* polls, and then the six axes.
struct JoystickPoll
{
    int action = 0;
    int value = 0;
};

idList<JoystickPoll> joystickPolls;

// The axes as the engine wants them: -1..1 with y down (SDL's convention,
// which idUsercmdGen and the GUIs were written against) and the triggers
// 0..1, the pads merged.
float padAxes[MAX_JOYSTICK_AXIS] = {};

// Whether the axes are reported: while a pad is connected, and until the
// zeros it left behind have been read once - idUsercmdGen keeps the last
// value it was told.
bool reportPadAxes = false;

// Which key each button pressed - its K_JOY_* key, Escape for Start, MOUSE1 in
// a cursor GUI - so the release lets go of that key whatever changed between.
int padHeldKeys[numPadButtons] = {};

// The first pad to connect gets the stock bindings if nothing is bound to the
// pad yet; set on a connect, done once the engine is up to take bindings.
bool padBindingsPending = false;

int joyEventFor(GamepadButton button)
{
    switch (button)
    {
        case GamepadButton::South: return J_BTN_SOUTH;
        case GamepadButton::East: return J_BTN_EAST;
        case GamepadButton::West: return J_BTN_WEST;
        case GamepadButton::North: return J_BTN_NORTH;
        case GamepadButton::LeftShoulder: return J_BTN_LSHOULDER;
        case GamepadButton::RightShoulder: return J_BTN_RSHOULDER;
        case GamepadButton::LeftStick: return J_BTN_LSTICK;
        case GamepadButton::RightStick: return J_BTN_RSTICK;
        case GamepadButton::Start: return J_BTN_START;
        case GamepadButton::Back: return J_BTN_BACK;
        case GamepadButton::DpadUp: return J_DPAD_UP;
        case GamepadButton::DpadDown: return J_DPAD_DOWN;
        case GamepadButton::DpadLeft: return J_DPAD_LEFT;
        case GamepadButton::DpadRight: return J_DPAD_RIGHT;
        case GamepadButton::Home:
        case GamepadButton::Count: break;
    }

    return -1;
}

D3GamepadType gamepadTypeFor(GamepadFamily family)
{
    switch (family)
    {
        case GamepadFamily::Nintendo: return D3_GAMEPAD_NINTENDO;
        case GamepadFamily::PlayStation: return D3_GAMEPAD_PLAYSTATION;
        case GamepadFamily::Xbox:
        case GamepadFamily::Generic: break;
    }

    return D3_GAMEPAD_XINPUT;
}

const char* gamepadTypeName(D3GamepadType type)
{
    switch (type)
    {
        case D3_GAMEPAD_NINTENDO: return "Nintendo-like";
        case D3_GAMEPAD_PLAYSTATION: return "Playstation-like";
        case D3_GAMEPAD_PLAYSTATION_OLD: return "Playstation2/3-like";
        case D3_GAMEPAD_XINPUT: break;
    }

    return "XBox-like";
}

void appendJoystickPoll(int action, int value)
{
    // Read only by idUsercmdGen::Joystick, which only runs with the pad on.
    if (!in_useGamepad.GetBool())
        return;

    // And it may not run for a while (a long load), so a backlog is bounded:
    // the oldest edges go first, and the axes are state, not polls.
    if (joystickPolls.Num() >= 256)
        joystickPolls.RemoveIndex(0);

    joystickPolls.Append(JoystickPoll {action, value});
}

// A key from the pad: queued for idEventLoop like any other, under the same
// ownership rule, but not polled as a keyboard key - idUsercmdGen hears the
// pad's buttons as joystick polls and its stick and trigger keys from the axes,
// as it did under SDL. MOUSE1, the click in a cursor GUI, is polled as the
// mouse button it stands for.
void padKey(int key, bool down)
{
    if (key <= 0 || key >= K_LAST_KEY)
        return;

    if (down ? buttonStates[key] : (!buttonStates[key] || keyOwners[key] != Feed::gamepad))
        return;

    debugKey(key, down, Feed::gamepad, "");
    keyOwners[key] = Feed::gamepad;

    auto event = sysEvent_t {};

    event.evType = SE_KEY;
    event.evValue = key;
    event.evValue2 = down ? 1 : 0;

    pushEvent(event);

    buttonStates[key] = down;

    if (key == K_MOUSE1)
        mousePolls.Append(MousePoll {M_ACTION1, down ? 1 : 0});
}

void padButtonDown(GamepadButton button)
{
    const auto index = (int) button;

    if (padHeldKeys[index] != 0)
        return;

    if (!in_useGamepad.GetBool())
    {
        common->Warning("Gamepad support is disabled! Set the in_useGamepad CVar to 1 to enable it!\n");
        return;
    }

    const auto jEvent = joyEventFor(button);

    if (jEvent < 0)
        return;

    auto key = K_FIRST_JOY + (jEvent - J_ACTION_FIRST);

    // Start is Escape, always: it opens and closes the menu, skips a
    // cinematic, and cannot be bound.
    if (button == GamepadButton::Start)
        key = K_ESCAPE;
    // With a cursor GUI in the world up, South and North click (North is what
    // Doom 3 BFG clicks with).
    else if ((button == GamepadButton::South || button == GamepadButton::North)
             && D3_IN_interactiveIngameGuiActive && sessLocal.GetActiveMenu() == nullptr)
        key = K_MOUSE1;

    // Held through another feed: nothing to press, and nothing for the
    // release to let go of.
    if (buttonStates[key])
        return;

    padHeldKeys[index] = key;

    if (key >= K_FIRST_JOY && key <= K_LAST_JOY)
        appendJoystickPoll(jEvent, 1);

    padKey(key, true);
}

void padButtonUp(GamepadButton button)
{
    const auto index = (int) button;
    const auto key = padHeldKeys[index];

    if (key == 0)
        return;

    padHeldKeys[index] = 0;

    if (key >= K_FIRST_JOY && key <= K_LAST_JOY)
        appendJoystickPoll(J_ACTION_FIRST + (key - K_FIRST_JOY), 0);

    padKey(key, false);
}

// A button going down on the first pad or up on the last, the menu asked
// first. A release always reaches the engine too, so nothing pressed before
// the menu took focus stays down.
void padButtonChanged(GamepadButton button, bool down)
{
    const auto menuUsedIt = dhewm3::ImGuiBackend::gamepadButton(button, down);

    if (!down)
        padButtonUp(button);
    else if (!menuUsedIt)
        padButtonDown(button);
}

Pad* findPad(int id)
{
    for (auto& pad: pads)
        if (pad.id == id)
            return &pad;

    return nullptr;
}

bool anyPadHolds(int index)
{
    for (const auto& pad: pads)
        if (pad.held[(size_t) index])
            return true;

    return false;
}

// The bindings in base/gamepad.cfg (or gamepad-d3xp.cfg), which upstream ships
// to be exec'd by hand. A browser has no base/ to put them in and no file to
// exec, and a pad that does nothing in game until the player has bound twenty
// keys is a pad that does not work - so a pad gets them when it connects and
// nothing at all is bound to it. A single binding of the player's own (save
// the touch stick's, which binds the left stick's four keys to what these do
// too) and none of this happens.
void bindDefaultPadKeys()
{
    for (auto key = (int) K_FIRST_JOY; key <= (int) K_LAST_JOY; ++key)
    {
        if (key >= K_JOY_STICK1_UP && key <= K_JOY_STICK1_RIGHT)
            continue;

        const auto* binding = idKeyInput::GetBinding(key);

        if (binding != nullptr && binding[0] != '\0')
            return;
    }

    const auto* game = cvarSystem->GetCVarString("fs_game");
    const auto d3xp = idStr::Icmp(game, "d3xp") == 0 || idStr::Icmp(game, "d3le") == 0;

    const struct
    {
        int key;
        const char* base;
        const char* d3xp;
    } bindings[] = {
        {K_JOY_BTN_SOUTH, "_moveUp", "_moveUp"},
        {K_JOY_BTN_WEST, "_impulse13", "_impulse13"},
        {K_JOY_BTN_BACK, "_impulse19", "_impulse19"},
        {K_JOY_BTN_LSTICK, "_speed", "_speed"},
        {K_JOY_BTN_RSTICK, "_moveDown", "_moveDown"},
        {K_JOY_BTN_LSHOULDER, "_impulse15", "_impulse15"},
        {K_JOY_BTN_RSHOULDER, "_impulse14", "_impulse14"},
        {K_JOY_DPAD_UP, "_impulse5", "_impulse8"},
        {K_JOY_DPAD_DOWN, "_impulse8", "_impulse11"},
        {K_JOY_DPAD_LEFT, "_impulse9", "_impulse12"},
        {K_JOY_DPAD_RIGHT, "_impulse0", "_impulse1"},
        {K_JOY_STICK1_UP, "_forward", "_forward"},
        {K_JOY_STICK1_DOWN, "_back", "_back"},
        {K_JOY_STICK1_LEFT, "_moveLeft", "_moveLeft"},
        {K_JOY_STICK1_RIGHT, "_moveRight", "_moveRight"},
        {K_JOY_STICK2_UP, "_lookUp", "_lookUp"},
        {K_JOY_STICK2_DOWN, "_lookDown", "_lookDown"},
        {K_JOY_STICK2_LEFT, "_left", "_left"},
        {K_JOY_STICK2_RIGHT, "_right", "_right"},
        {K_JOY_TRIGGER1, "_impulse11", "_impulse0"},
        {K_JOY_TRIGGER2, "_attack", "_attack"},
    };

    for (const auto& binding: bindings)
    {
        const auto* current = idKeyInput::GetBinding(binding.key);

        if (current == nullptr || current[0] == '\0')
            idKeyInput::SetBinding(binding.key, d3xp ? binding.d3xp : binding.base);
    }

    common->Printf("Gamepad: nothing was bound to it, so it has the bindings of %s now "
                   "(Settings > Controls changes them)\n",
                   d3xp ? "base/gamepad-d3xp.cfg" : "base/gamepad.cfg");
}

// The pads GameInput lists now, before the frame's events: a new one is
// announced and gets its layout. Also on the frame drainGameInput otherwise
// skips, so a pad connected before the engine started is known.
void padsConnected(const GameInputFrame& frame)
{
    for (auto& pad: pads)
        pad.isNew = false;

    for (const auto& state: frame.gamepads())
    {
        if (findPad(state.id()) != nullptr)
            continue;

        auto pad = Pad {};

        pad.id = state.id();
        pad.isNew = true;
        pads.push_back(pad);

        const auto type = gamepadTypeFor(state.family());

        common->Printf("Gamepad %d connected, as type %s\n", state.id(), gamepadTypeName(type));

        // The binding names follow the layout, and the main menu's bindings
        // window redraws them when the cvar says it changed.
        if (type != gamepadType)
        {
            gamepadType = type;

            if (joy_gamepadLayout.GetInteger() == -1)
                joy_gamepadLayout.SetModified();
        }

        padBindingsPending = true;
    }
}

// The pads GameInput no longer lists, after the frame's events: whatever one
// still held is let go of, unless another pad holds it too.
void padsDisconnected(const GameInputFrame& frame)
{
    const auto& listed = frame.gamepads();

    for (auto index = 0; index < (int) pads.size();)
    {
        const auto id = pads[(size_t) index].id;
        auto present = false;

        for (const auto& state: listed)
            present = present || state.id() == id;

        if (present)
        {
            ++index;
            continue;
        }

        const auto held = pads[(size_t) index].held;

        pads.erase(pads.begin() + index);

        for (auto button = 0; button < numPadButtons; ++button)
            if (held[(size_t) button] && !anyPadHolds(button))
                padButtonChanged((GamepadButton) button, false);

        common->Printf("Gamepad %d disconnected\n", id);
    }
}

// One GamepadDown or GamepadUp, in the order the frame has them, so a tap
// between two frames is a press and a release.
void padEvent(const InputEvent& event)
{
    auto* pad = findPad(event.gamepad);
    const auto index = (int) event.code;

    if (pad == nullptr || index < 0 || index >= numPadButtons)
        return;

    const auto bit = (size_t) index;

    if (event.type == InputEventType::GamepadDown)
    {
        if (pad->isNew)
        {
            pad->ignored.set(bit);
            return;
        }

        if (pad->held[bit])
            return;

        const auto wasHeld = anyPadHolds(index);

        pad->held.set(bit);

        if (!wasHeld)
            padButtonChanged((GamepadButton) index, true);
    }
    else
    {
        if (pad->ignored[bit])
        {
            pad->ignored.reset(bit);
            return;
        }

        if (!pad->held[bit])
            return;

        pad->held.reset(bit);

        if (!anyPadHolds(index))
            padButtonChanged((GamepadButton) index, false);
    }
}

// The axes, once a frame after the events.
void padAxesChanged(const GameInputFrame& frame)
{
    if (padBindingsPending && common->IsInitialized())
    {
        padBindingsPending = false;
        bindDefaultPadKeys();
    }

    // Each axis from the pad that pushes it furthest, in eacp's convention:
    // sticks -1..1 with y up, triggers 0..1, raw.
    float merged[numPadAxes] = {};

    for (const auto& state: frame.gamepads())
    {
        for (auto axis = 0; axis < numPadAxes; ++axis)
        {
            const auto value = state.axis((GamepadAxis) axis);

            if (std::fabs(value) > std::fabs(merged[axis]))
                merged[axis] = value;
        }
    }

    const auto connected = !frame.gamepads().empty();
    const auto menuUsesThem = dhewm3::ImGuiBackend::gamepadAxes(merged, connected);

    float axes[MAX_JOYSTICK_AXIS] = {};

    if (connected && !menuUsesThem && in_useGamepad.GetBool())
    {
        axes[AXIS_LEFT_X] = merged[(int) GamepadAxis::LeftX];
        axes[AXIS_LEFT_Y] = -merged[(int) GamepadAxis::LeftY];
        axes[AXIS_RIGHT_X] = merged[(int) GamepadAxis::RightX];
        axes[AXIS_RIGHT_Y] = -merged[(int) GamepadAxis::RightY];
        axes[AXIS_LEFT_TRIG] = merged[(int) GamepadAxis::LeftTrigger];
        axes[AXIS_RIGHT_TRIG] = merged[(int) GamepadAxis::RightTrigger];
    }

    memcpy(padAxes, axes, sizeof(padAxes));

    if (connected)
        reportPadAxes = true;

    // The directions as keys, past half way - SDL's 16384 of 32767.
    constexpr auto half = 0.5f;

    padKey(K_JOY_STICK1_LEFT, axes[AXIS_LEFT_X] < -half);
    padKey(K_JOY_STICK1_RIGHT, axes[AXIS_LEFT_X] > half);
    padKey(K_JOY_STICK1_UP, axes[AXIS_LEFT_Y] < -half);
    padKey(K_JOY_STICK1_DOWN, axes[AXIS_LEFT_Y] > half);
    padKey(K_JOY_STICK2_LEFT, axes[AXIS_RIGHT_X] < -half);
    padKey(K_JOY_STICK2_RIGHT, axes[AXIS_RIGHT_X] > half);
    padKey(K_JOY_STICK2_UP, axes[AXIS_RIGHT_Y] < -half);
    padKey(K_JOY_STICK2_DOWN, axes[AXIS_RIGHT_Y] > half);
    padKey(K_JOY_TRIGGER1, axes[AXIS_LEFT_TRIG] > half);
    padKey(K_JOY_TRIGGER2, axes[AXIS_RIGHT_TRIG] > half);

    // The sticks for the menu cursor, every 16 ms as sys/events.cpp sent
    // them, in percent past the dead zone; idUserInterfaceLocal ignores the
    // rest, and a zero.
    static auto lastSent = 0;
    const auto now = Sys_Milliseconds();

    if (now - lastSent < 16)
        return;

    lastSent = now;

    const auto deadZone = idMath::ClampFloat(0.0f, 0.99f, joy_deadZone.GetFloat());

    for (auto axis = (int) AXIS_LEFT_X; axis <= (int) AXIS_RIGHT_Y; ++axis)
    {
        auto value = std::fabs(axes[axis]);

        if (value < deadZone)
            continue;

        value = (value - deadZone) / (1.0f - deadZone);

        const auto percent = (int) (value * 100.0f) * (axes[axis] < 0.0f ? -1 : 1);

        if (percent == 0)
            continue;

        auto event = sysEvent_t {};

        event.evType = SE_JOYSTICK;
        event.evValue = axis;
        event.evValue2 = percent;

        pushEvent(event);
    }
}

} // namespace

/*
===============
Sys_SetInteractiveIngameGuiActive

Tell the input system that currently an interactive *ingame* UI has focus, so
there is an active cursor. Used for an ungodly hack to make gamepad button
south (A) behave like the left mouse button in that case, so "clicking" with a
gamepad in the PDA (and ingame GUIs) works as expected. Not set for proper
menus like the main menu - the gamepad hacks for those are in
idUserInterfaceLocal::HandleEvent(). Called with ui = NULL to clear the state.

sys/events.cpp's, unchanged; idUsercmdGen reads the flag too, to move the
cursor with the stick.
===============
*/
void Sys_SetInteractiveIngameGuiActive(bool active, idUserInterface* ui)
{
    static idList<idUserInterface*> lastuis;

    if (ui == nullptr)
    {
        // special case for clearing
        D3_IN_interactiveIngameGuiActive = false;
        lastuis.Clear();
        return;
    }

    const auto idx = lastuis.FindIndex(ui);

    if (sessLocal.GetActiveMenu() == nullptr && active)
    {
        // add ui to lastuis, if it has been activated and no proper menu
        // (like main menu) is currently open
        if (idx == -1)
            lastuis.Append(ui);
    }
    else if (idx != -1)
    {
        // if the UI is in lastuis and has been deactivated, or there is a
        // proper menu opened, remove it from the list. This both handles the
        // regular deactivate case and works around main-menu-in-multiplayer
        // weirdness: that menu calls idUserInterface::Activate() with activate
        // = true twice, but on the first call sessLocal.GetActiveMenu() is NULL,
        // so it is removed once it turns out to be a "proper" menu after all.
        // The list rather than one UI is for an ingame UI that stays focused
        // while the multiplayer main menu or the PDA opens over it.
        lastuis.RemoveIndex(idx);
    }

    D3_IN_interactiveIngameGuiActive = lastuis.Num() != 0;
}

/*
================================================================================

    the engine's side of the queue

================================================================================
*/

sysEvent_t Sys_GetEvent()
{
    if (eventQueue.Num() == 0)
        return noEvent;

    auto event = eventQueue[0];
    eventQueue.RemoveIndex(0);

    return event;
}

void Sys_ClearEvents()
{
    // The engine frees evPtr on the events it is handed; the ones dropped here
    // were never handed over, so this is the only place that owns them.
    for (int i = 0; i < eventQueue.Num(); ++i)
        if (eventQueue[i].evPtr != nullptr)
            Mem_Free(eventQueue[i].evPtr);

    eventQueue.Clear();

    keyPolls.SetNum(0, false);
    mousePolls.SetNum(0, false);
    joystickPolls.SetNum(0, false);

    memset(buttonStates, 0, sizeof(buttonStates));

    // The pads' buttons are forgotten with the keys they pressed: their
    // releases, when they come, find nothing held. The axes are state and are
    // read again next frame.
    for (auto& pad: pads)
    {
        pad.held.reset();
        pad.ignored.reset();
    }

    memset(padHeldKeys, 0, sizeof(padHeldKeys));
    memset(padAxes, 0, sizeof(padAxes));
}

/*
    GameInput's events, into the queue.

    Once a frame, from Sys_GenerateEvents - the engine's own "pump all the
    events" at the head of idCommonLocal::Frame, and on the main thread, which
    is the one GameInput::snapshot() has to be called from. After
    handleMouseGrab, so the frame's events are judged by the mode the frame is
    in.

    The frame's *events* rather than its state, and in the order they arrived:
    idUsercmdGen and the bindings both read SE_KEY edges, so a key pressed and
    released between two frames has to reach the engine as a down and an up,
    one after the other, or the tap is lost - isDown() alone would never show
    it. GameInputFrame keeps both edges of such a tap in events().
*/
static void drainGameInput()
{
    using eacp::Graphics::InputEventType;
    using eacp::Graphics::MouseButton;

    static auto* input = (eacp::Graphics::GameInput*) nullptr;
    static auto drained = false;
    static std::string reportedBackend;

    // A different GameInput is a new one - nothing it queued is old news.
    if (input != dhewm3::Input::getGameInput())
    {
        input = dhewm3::Input::getGameInput();
        drained = false;
        reportedBackend.clear();
    }

    if (input == nullptr)
        return;

    const auto& frame = input->snapshot();

    // Which feed GameInput is on, said once and again whenever it changes. On
    // macOS it starts on the window's events and moves onto GameController at
    // the first key, and the first mouse movement, GameController delivers -
    // so this is also the one place a user can see that it did.
    const auto backend = input->backendName();

    if (reportedBackend != backend)
    {
        reportedBackend.assign(backend.data(), backend.size());
        common->Printf("GameInput: keyboard and mouse from %s\n", reportedBackend.c_str());
    }

    // The pads first, the first drain included, so one connected before the
    // engine started is known and its buttons can be heard from the next.
    padsConnected(frame);

    // The first drain carries whatever was pressed while the engine was not yet
    // there to be told - the demo download, the boot - which the view's feed
    // drops too. The state it leaves behind is kept: a key still held then is
    // released like any other.
    if (!drained)
    {
        drained = true;
        return;
    }

    auto movedX = 0.0f;
    auto movedY = 0.0f;

    for (const auto& event: frame.events())
    {
        switch (event.type)
        {
            case InputEventType::KeyDown:
                if (feedTakesPresses(Feed::gameInput))
                    pressKey(keynumFor(event.code), Feed::gameInput);
                break;

            case InputEventType::KeyUp:
                releaseKey(keynumFor(event.code), Feed::gameInput);
                break;

            case InputEventType::MouseDown:
            case InputEventType::MouseUp:
            {
                // GCMouse names a fourth button - its first auxiliary one -
                // which the view's feed cannot (plan.md §5, gap 15).
                auto key = 0;
                auto action = 0;

                switch ((MouseButton) event.code)
                {
                    case MouseButton::Left: key = K_MOUSE1; action = M_ACTION1; break;
                    case MouseButton::Right: key = K_MOUSE2; action = M_ACTION2; break;
                    case MouseButton::Middle: key = K_MOUSE3; action = M_ACTION3; break;
                    case MouseButton::Other: key = K_MOUSE4; action = M_ACTION4; break;
                }

                if (key != 0)
                    mouseButtonChanged(key,
                                       action,
                                       event.type == InputEventType::MouseDown,
                                       Feed::gameInput);
                break;
            }

            case InputEventType::MouseMove:
                movedX += event.delta.x;
                movedY += event.delta.y;

                if (inGameInputMode)
                    dhewm3::Input::relativeMotion(event.delta.x, event.delta.y);
                break;

            case InputEventType::GamepadDown:
            case InputEventType::GamepadUp:
                padEvent(event);
                break;

            // The frame's list of pads says the same, and is what
            // padsConnected and padsDisconnected read.
            case InputEventType::GamepadConnected:
            case InputEventType::GamepadDisconnected:
                break;
        }
    }

    padsDisconnected(frame);
    padAxesChanged(frame);

    // What the ring had no room for is summed into mouseDelta() and is in no
    // event, so the difference is the movement the events above missed.
    const auto total = frame.mouseDelta();

    if (inGameInputMode)
        dhewm3::Input::relativeMotion(total.x - movedX, total.y - movedY);

    if (in_debugInput.GetBool() && (total.x != 0.0f || total.y != 0.0f))
        common->Printf("in_debugInput: mouse %.1f %.1f from GameInput%s\n",
                       total.x,
                       total.y,
                       inGameInputMode ? "" : " (not in game, dropped)");
}

void Sys_GenerateEvents()
{
    D3P_ScopedCPUSample(Sys_GenerateEvents);

    handleMouseGrab();

    if (auto* line = Sys_ConsoleInput())
        pushConsoleEvent(line);

    // The view's events need no pumping - eacp's loop delivers them by
    // callback, between frames, so they are queued by the time this runs.
    // GameInput's are taken now.
    drainGameInput();
}

/*
================================================================================

    polling - what idUsercmdGen reads

================================================================================
*/

int Sys_PollKeyboardInputEvents()
{
    return keyPolls.Num();
}

int Sys_ReturnKeyboardInputEvent(const int n, int& key, bool& state)
{
    if (n >= keyPolls.Num())
        return 0;

    key = keyPolls[n].key;
    state = keyPolls[n].state;

    return 1;
}

void Sys_EndKeyboardInputEvents()
{
    keyPolls.SetNum(0, false);
}

int Sys_PollMouseInputEvents()
{
    return mousePolls.Num();
}

int Sys_ReturnMouseInputEvent(const int n, int& action, int& value)
{
    if (n >= mousePolls.Num())
        return 0;

    action = mousePolls[n].action;
    value = mousePolls[n].value;

    return 1;
}

void Sys_EndMouseInputEvents()
{
    mousePolls.SetNum(0, false);
}

/*
================================================================================

    names, and the rest of the input surface

    The engine calls all of this every frame whether or not anything is bound,
    so none of it may be left undefined.

================================================================================
*/

const char* Sys_GetScancodeName(int key)
{
    if (key >= K_FIRST_SCANCODE && key <= K_LAST_SCANCODE)
        return scancodeNames[key - K_FIRST_SCANCODE].name;

    return nullptr;
}

// !! The returned string is only valid until the next call. !!
static const char* localizedScancodeName(int key, bool useUtf8)
{
    if (key < K_FIRST_SCANCODE || key > K_LAST_SCANCODE)
        return nullptr;

    const auto& mapping = scancodeNames[key - K_FIRST_SCANCODE];

    if (mapping.keyCode != KeyCode::Unknown)
    {
        const auto characters = Keyboard::keyCodeToCharacter(mapping.keyCode);

        if (!characters.empty())
        {
            // A key is named by the character it prints, uppercased - "A"
            // rather than "a" - which is what SDL_GetKeyName returns and what
            // the settings menu expects to draw.
            static char utf8Name[32];
            static char isoName[32];

            idStr::Copynz(utf8Name, characters.c_str(), sizeof(utf8Name));

            if (useUtf8)
            {
                // Only the ASCII half can be uppercased byte-wise; a multi-byte
                // character is returned as it came.
                if (utf8Name[0] >= 'a' && utf8Name[0] <= 'z' && utf8Name[1] == '\0')
                    utf8Name[0] -= 'a' - 'A';

                return utf8Name;
            }

            // Doom 3's own font is ISO-8859-1 ("High ASCII") and cannot print
            // anything else, so a name that will not convert falls back to
            // "SC_*" rather than being drawn as mojibake.
            auto* converted = D3_UTF8toISO8859_1(utf8Name, isoName, sizeof(isoName));

            if (converted != nullptr && isoName[0] != '\0')
            {
                auto first = (unsigned char) isoName[0];
                auto lower = (first >= 'a' && first <= 'z')
                          || (first >= 0xE0 && first <= 0xFE && first != 0xF7);

                if (lower)
                    isoName[0] = (char) (first - 32);

                return isoName;
            }
        }
    }

    return mapping.name;
}

const char* Sys_GetLocalizedScancodeName(int key)
{
    return localizedScancodeName(key, false);
}

const char* Sys_GetLocalizedScancodeNameUTF8(int key)
{
    return localizedScancodeName(key, true);
}

// Returns the K_SC_* keynum for a scancode name like "SC_A", or -1 if there is
// none. Only worth calling for a name that starts with "SC_" (or "sc_").
int Sys_GetKeynumForScancodeName(const char* name)
{
    for (int index = 0; index < K_NUM_SCANCODES; ++index)
        if (idStr::Icmp(name, scancodeNames[index].name) == 0)
            return index + K_FIRST_SCANCODE;

    return -1;
}

unsigned char Sys_GetConsoleKey(bool shifted)
{
    if (in_ignoreConsoleKey.GetBool())
        return 0;

    if (!consoleKeyMappingReady || in_kbd.IsModified())
    {
        initConsoleKeyMapping();
        in_kbd.ClearModified();
    }

    const auto& mapping = consoleKeyMappings[consoleKeyMappingIdx];

    return shifted ? mapping.keyShifted : mapping.key;
}

unsigned char Sys_MapCharForKey(int key)
{
    return (unsigned char) (key & 0xff);
}

void Sys_InitInput()
{
    initConsoleKeyMapping();
    in_kbd.ClearModified();
}

void Sys_ShutdownInput()
{
    Sys_ClearEvents();
}

void Sys_InitScanTable()
{
}

// The layout the pad's names follow: joy_gamepadLayout, or with -1 the one of
// the pad that connected last.
static int gamepadLayout()
{
    const auto layout = joy_gamepadLayout.GetInteger();

    if (layout == -1)
        return gamepadType;

    if (layout < D3_GAMEPAD_XINPUT || layout > D3_GAMEPAD_PLAYSTATION_OLD)
    {
        common->Warning("joy_gamepadLayout has invalid value %d !\n", layout);
        return D3_GAMEPAD_XINPUT;
    }

    return layout;
}

// The start button is not bindable, but the settings menu uses its name.
const char* D3_GetGamepadStartButtonName()
{
    switch (gamepadLayout())
    {
        case D3_GAMEPAD_NINTENDO: return "Pad (+)";
        case D3_GAMEPAD_PLAYSTATION: return "Pad Options";
        default: return "Pad Start";
    }
}

// sys/events.cpp's names (its SDL2 branch), kept short because Doom 3's
// bindings window has little room for them. The four face buttons and Back
// are named by the layout; eacp reports them by position, as SDL2 did with
// SDL_GAMECONTROLLER_USE_BUTTON_LABELS off.
const char* Sys_GetLocalizedJoyKeyName(int key)
{
    if (key < K_FIRST_JOY || key > K_LAST_JOY)
        return nullptr;

    if (key <= K_JOY_BTN_BACK)
    {
        //                                       South      East          West          North           Back
        static const char* xboxBtnNames[5] = {"Pad A", "Pad B", "Pad X", "Pad Y", "Pad Back"};
        static const char* nintendoBtnNames[5] = {"Pad B", "Pad A", "Pad Y", "Pad X", "Pad -"};
        static const char* psBtnNames[5] = {"Pad Cross", "Pad Circle", "Pad Square", "Pad Triangle", "Pad Share"};

        const auto index = key - K_JOY_BTN_SOUTH;

        switch (gamepadLayout())
        {
            case D3_GAMEPAD_NINTENDO: return nintendoBtnNames[index];
            case D3_GAMEPAD_PLAYSTATION_OLD:
                if (key == K_JOY_BTN_BACK)
                    return "Pad Select";
                return psBtnNames[index];
            case D3_GAMEPAD_PLAYSTATION: return psBtnNames[index];
            default: return xboxBtnNames[index];
        }
    }

    switch (key)
    {
        // Guide can't be used (it opens Steam, or the system's overlay), and
        // Start is Escape, so neither can be bound.
        case K_JOY_BTN_GUIDE:
        case K_JOY_BTN_START: return nullptr;

        case K_JOY_BTN_LSTICK: return "Pad LStick";
        case K_JOY_BTN_RSTICK: return "Pad RStick";
        case K_JOY_BTN_LSHOULDER: return "Pad LShoulder";
        case K_JOY_BTN_RSHOULDER: return "Pad RShoulder";

        case K_JOY_DPAD_UP: return "DPad Up";
        case K_JOY_DPAD_DOWN: return "DPad Down";
        case K_JOY_DPAD_LEFT: return "DPad Left";
        case K_JOY_DPAD_RIGHT: return "DPad Right";

        // Named for upstream's configs; eacp reports none of these five.
        case K_JOY_BTN_MISC1: return "Pad Misc";
        case K_JOY_BTN_RPADDLE1: return "Pad P1";
        case K_JOY_BTN_LPADDLE1: return "Pad P3";
        case K_JOY_BTN_RPADDLE2: return "Pad P2";
        case K_JOY_BTN_LPADDLE2: return "Pad P4";

        case K_JOY_STICK1_UP: return "Stick1 Up";
        case K_JOY_STICK1_DOWN: return "Stick1 Down";
        case K_JOY_STICK1_LEFT: return "Stick1 Left";
        case K_JOY_STICK1_RIGHT: return "Stick1 Right";

        case K_JOY_STICK2_UP: return "Stick2 Up";
        case K_JOY_STICK2_DOWN: return "Stick2 Down";
        case K_JOY_STICK2_LEFT: return "Stick2 Left";
        case K_JOY_STICK2_RIGHT: return "Stick2 Right";

        case K_JOY_TRIGGER1: return "Trigger 1";
        case K_JOY_TRIGGER2: return "Trigger 2";

        default: break;
    }

    return nullptr;
}

// eacp's GameInput has no rumble on any platform.
void Sys_SetRumble(int, int, int)
{
}

/*
================================================================================

    the touch controls

    sys/web/touch.js draws a stick, a look area and buttons over the canvas on
    phones and tablets, and calls these; on iOS sys/ios/TouchOverlay.mm is the
    same controls as a native view over the game's, calling the same functions
    (declared in Touch.h). Compiled on every platform: a desktop app simply has
    no host calling them, and whether a host shows its controls is decided at
    run time (in_touchControls, below). A browser on a phone has no pointer
    lock and nothing for GameInput to read, and touches synthesized into mouse
    and key events would have to get past both feeds' rules - so the controls
    reach the queue directly, as a third feed with the same ownership rule:
    a touch release only lets go of what a touch press pressed.

    The stick is reported as the left stick of a gamepad, which is what makes
    it analog: idUsercmdGen scales the movement by how far it is pushed, after
    joy_deadZone. The buttons are named by the binding they stand for and press
    whichever key carries it, so a player's own bindings are honoured.

================================================================================
*/

// Whether the controls are on screen: -1 (the default) where eacp says the
// primary pointer is a finger (Graphics::primaryPointerIsTouch: always on iOS,
// a coarse primary pointer in a browser - a phone or a tablet, never a desktop,
// touch screen or not), 0 never, 1 always (on a desktop browser they work with
// the mouse). Both hosts poll it once a frame (DHEWM3_TOUCH_STATE_WANTED), so a
// change shows at once; the web page's Touch button and the Quick Start panel
// set it, and ?touch=0/1/auto on the page does through +set. It exists on every
// platform; where no host draws controls (a desktop app) it has nothing to
// show, and the Quick Start panel says so rather than pretend.
static idCVar in_touchControls("in_touchControls",
                               "-1",
                               CVAR_SYSTEM | CVAR_ARCHIVE | CVAR_NOCHEAT | CVAR_INTEGER,
                               "on-screen touch controls: -1 auto (on a device worked by a "
                               "finger), 0 off, 1 on",
                               idCmdSystem::ArgCompletion_Integer<-1, 1>);

namespace
{
// Whether a host that draws the controls has said it is there (touch.js on the
// web, TouchOverlay.mm on iOS). Nothing does in a desktop app.
bool touchHostAttached = false;

// in_touchControls, read as auto until the engine is up: the cvar is 0 before
// the cvar system has read it in, and dhewm.cfg has not been read either.
int touchControlsMode()
{
    if (!dhewm3::Input::engineWantsInput())
        return DHEWM3_TOUCH_CONTROLS_AUTO;

    const auto mode = in_touchControls.GetInteger();

    if (mode == DHEWM3_TOUCH_CONTROLS_OFF || mode == DHEWM3_TOUCH_CONTROLS_ON)
        return mode;

    return DHEWM3_TOUCH_CONTROLS_AUTO;
}

bool touchControlsWanted()
{
    const auto mode = touchControlsMode();

    if (mode == DHEWM3_TOUCH_CONTROLS_AUTO)
        return eacp::Graphics::primaryPointerIsTouch();

    return mode == DHEWM3_TOUCH_CONTROLS_ON;
}

// -1..1 each way, y pointing down (up is forward, as on a gamepad). Reported to
// idUsercmdGen once the stick has been touched; never before, so a page that
// shows no controls feeds the engine nothing new.
float touchStickX = 0.0f;
float touchStickY = 0.0f;
bool touchStickUsed = false;

// The actions touch.js has buttons for, by index; nullptr is Escape, which is
// pressed as the key itself rather than looked up (it is what opens and
// closes the menu, skips a cinematic and closes the PDA, whatever is bound).
const char* const touchBindings[] = {
    nullptr,      // 0 menu / Escape
    "_attack",    // 1 fire, and the click for the GUIs in the world
    "_moveup",    // 2 jump
    "_movedown",  // 3 crouch
    "_impulse13", // 4 reload
    "_impulse14", // 5 next weapon
    "_impulse15", // 6 previous weapon
    "_impulse11", // 7 flashlight
    "_impulse19", // 8 PDA
    "_speed",     // 9 run
};

constexpr auto numTouchActions = (int) std::size(touchBindings);

// Which key each held action pressed, so its release lets go of the same key
// even if the bindings changed in between.
int touchHeldKeys[numTouchActions] = {};

// A press or release from the touch feed: whatever the mode, but never a key
// another feed holds, and never a release of a key it did not press.
void touchKey(int key, bool down)
{
    if (key <= 0 || key >= K_LAST_KEY)
        return;

    if (down ? buttonStates[key] : (!buttonStates[key] || keyOwners[key] != Feed::touch))
        return;

    debugKey(key, down, Feed::touch, "");
    keyOwners[key] = Feed::touch;

    auto action = 0;

    switch (key)
    {
        case K_MOUSE1: action = M_ACTION1; break;
        case K_MOUSE2: action = M_ACTION2; break;
        case K_MOUSE3: action = M_ACTION3; break;
        default: break;
    }

    if (action == 0)
    {
        pushKeyEvent(key, down);
        return;
    }

    // A mouse button, queued and polled the way mouseButtonChanged does it.
    auto event = sysEvent_t {};

    event.evType = SE_KEY;
    event.evValue = key;
    event.evValue2 = down ? 1 : 0;

    pushEvent(event);

    buttonStates[key] = down;
    mousePolls.Append(MousePoll {action, down ? 1 : 0});
}

// The key a binding is on - the first one, as the keyboard has it - or, with
// nothing bound to it, a spare key bound to it now (K_AUX1 and up, which no
// keyboard or mouse here can press), so a button never does nothing.
int touchKeyForAction(int index)
{
    const auto* binding = touchBindings[index];

    if (binding == nullptr)
        return K_ESCAPE;

    // The mouse buttons first, so fire is MOUSE1 - the button the GUIs expect -
    // rather than CTRL, which the modifier polling also has a say over.
    for (auto key = (int) K_MOUSE1; key <= (int) K_MOUSE8; ++key)
    {
        if (idKeyInput::KeyIsBoundTo(key, binding))
            return key;
    }

    for (auto key = 1; key < K_LAST_KEY; ++key)
    {
        // Not the wheel, which has no held state, nor the touch stick's own.
        if ((key >= K_MOUSE1 && key <= K_MWHEELUP) || (key >= K_JOY_STICK1_UP && key <= K_LAST_JOY))
            continue;

        if (idKeyInput::KeyIsBoundTo(key, binding))
            return key;
    }

    // Not contiguous in keyNum_t, hence the table; one per action.
    static const int spareKeys[] = {K_AUX1, K_AUX2, K_AUX3, K_AUX4, K_AUX5, K_AUX6,
                                    K_AUX7, K_AUX8, K_AUX9, K_AUX10, K_AUX11, K_AUX12};
    static_assert(std::size(spareKeys) >= std::size(touchBindings));

    const auto spare = spareKeys[index];

    idKeyInput::SetBinding(spare, binding);
    common->Printf("touch: nothing was bound to %s, bound %s to it\n",
                   binding,
                   idKeyInput::KeyNumToString(spare, false));

    return spare;
}

// The stick moves through the four keys of the gamepad's left stick, which
// have no bindings by default.
void bindTouchStick()
{
    const struct
    {
        int key;
        const char* binding;
    } stick[] = {
        {K_JOY_STICK1_UP, "_forward"},
        {K_JOY_STICK1_DOWN, "_back"},
        {K_JOY_STICK1_LEFT, "_moveleft"},
        {K_JOY_STICK1_RIGHT, "_moveright"},
    };

    for (const auto& direction: stick)
    {
        const auto* current = idKeyInput::GetBinding(direction.key);

        if (current == nullptr || current[0] == '\0')
            idKeyInput::SetBinding(direction.key, direction.binding);
    }
}
} // namespace

extern "C" {

// A host that draws the controls: once, before it first asks for the state.
EMSCRIPTEN_KEEPALIVE void dhewm3_touch_host_attached()
{
    touchHostAttached = true;
}

// Whether this platform has on-screen controls at all, for the Quick Start
// panel: a host has attached.
EMSCRIPTEN_KEEPALIVE int dhewm3_touch_host_present()
{
    return touchHostAttached ? 1 : 0;
}

// What the page needs to know to show the right controls, as bits: 1 the
// engine takes input, 2 the player is in game (relative mouse: the world, a
// GUI in it, or the PDA), 4 a menu is open, 8 the console is down, 16 the
// controls are wanted at all (in_touchControls; with or without input).
EMSCRIPTEN_KEEPALIVE int dhewm3_touch_state()
{
    const auto wanted = touchControlsWanted() ? DHEWM3_TOUCH_STATE_WANTED : 0;

    if (!dhewm3::Input::engineWantsInput())
        return wanted;

    auto state = 1 | wanted;

    if (inRelativeMouseMode)
        state |= 2;
    if (sessLocal.GetActiveMenu() != nullptr)
        state |= 4;
    if (console->Active())
        state |= 8;

    return state;
}

// in_touchControls, for the web page's Touch button and the Quick Start
// panel: -1 auto, 0 off, 1 on (-1 until the engine is up). Setting it is
// archived like any other setting, so dhewm.cfg remembers it.
EMSCRIPTEN_KEEPALIVE int dhewm3_touch_controls_mode()
{
    return touchControlsMode();
}

EMSCRIPTEN_KEEPALIVE void dhewm3_touch_set_controls_mode(int mode)
{
    if (!dhewm3::Input::engineWantsInput())
        return;

    if (mode != DHEWM3_TOUCH_CONTROLS_OFF && mode != DHEWM3_TOUCH_CONTROLS_ON)
        mode = DHEWM3_TOUCH_CONTROLS_AUTO;

    in_touchControls.SetInteger(mode);
}

// One of touchBindings, pressed or released.
EMSCRIPTEN_KEEPALIVE void dhewm3_touch_action(int index, int down)
{
    if (!dhewm3::Input::engineWantsInput() || index < 0 || index >= numTouchActions)
        return;

    if (down != 0)
    {
        if (touchHeldKeys[index] != 0)
            return;

        const auto key = touchKeyForAction(index);

        // Held by another feed (or another button on the same key): nothing
        // to press, and nothing for this button's release to let go of.
        if (key <= 0 || key >= K_LAST_KEY || buttonStates[key])
            return;

        touchHeldKeys[index] = key;
        touchKey(key, true);
    }
    else
    {
        const auto key = touchHeldKeys[index];

        touchHeldKeys[index] = 0;
        touchKey(key, false);
    }
}

// Mouse look, in the engine's mouse units (touch.js scales its CSS pixels).
// Only in game: in a menu the pointer is a position, dhewm3_touch_pointer's.
EMSCRIPTEN_KEEPALIVE void dhewm3_touch_look(float dx, float dy)
{
    if (!dhewm3::Input::engineWantsInput() || !inRelativeMouseMode)
        return;

    dhewm3::Input::relativeMotion(dx, dy);
}

// The stick, x and y in -1..1 with its length at most 1, past touch.js's own
// dead zone (0 is centred). Stretched here so that the engine's dead zone,
// which it applies again, starts at the stick's first movement.
EMSCRIPTEN_KEEPALIVE void dhewm3_touch_stick(float x, float y)
{
    if (!dhewm3::Input::engineWantsInput())
        return;

    if (!touchStickUsed)
    {
        touchStickUsed = true;
        bindTouchStick();
    }

    const auto length = idMath::Sqrt(x * x + y * y);

    if (length <= 0.0001f)
    {
        touchStickX = touchStickY = 0.0f;
        return;
    }

    const auto deadZone = idMath::ClampFloat(0.0f, 0.9f, joy_deadZone.GetFloat());
    const auto stretched = idMath::ClampFloat(0.0f, 1.0f, deadZone + (1.0f - deadZone) * length);

    touchStickX = x / length * stretched;
    touchStickY = y / length * stretched;
}

// A finger as the mouse in a menu: where it is, in CSS pixels from the
// canvas's top left, and phase 0 for down (move there, press), 1 for a move,
// 2 for up (move there, release). The release is let through in game too, so
// a menu that closes under the finger does not leave the button held.
//
// This is the mouse's own path, the view feed's mouseMotion and mouseButton,
// as a left button: out of game that feed takes presses, the settings menu
// (ImGui) gets first refusal as it does for a mouse, and the motion lands
// ahead of the press, so a tap clicks where the finger is.
EMSCRIPTEN_KEEPALIVE void dhewm3_touch_pointer(float x, float y, int phase)
{
    if (!dhewm3::Input::engineWantsInput())
        return;

    auto event = MouseEvent {};

    event.pos = {x, y};
    event.downPos = event.pos;
    event.button = MouseButton::Left;

    if (!inRelativeMouseMode)
    {
        dhewm3::Input::mouseMotion(event);

        if (phase == 0)
            dhewm3::Input::mouseButton(event, true);
    }

    if (phase == 2)
        dhewm3::Input::mouseButton(event, false);
}

} // extern "C"

/*
================================================================================

    what idUsercmdGen polls for the pad

    The pads' button edges in order, then all six axes - every time while
    there is something to report, because the engine keeps the last value it
    was told, so an axis has to be told again until it is back at zero.

================================================================================
*/

namespace
{
// Whether the axes are reported at all: while a pad is connected (and once
// after), or once the touch stick has been used.
bool axesReported()
{
    if (touchStickUsed)
        return true;

    return reportPadAxes;
}

// The left stick is the touch stick's while a finger pushes it, the pads'
// otherwise; the rest are the pads'.
float reportedAxis(int axis)
{
    const auto touchPushed = touchStickUsed && (touchStickX != 0.0f || touchStickY != 0.0f);

    if (touchPushed && axis == AXIS_LEFT_X)
        return touchStickX;

    if (touchPushed && axis == AXIS_LEFT_Y)
        return touchStickY;

    return padAxes[axis];
}
} // namespace

int Sys_PollJoystickInputEvents(int)
{
    return joystickPolls.Num() + (axesReported() ? (int) MAX_JOYSTICK_AXIS : 0);
}

int Sys_ReturnJoystickInputEvent(const int n, int& action, int& value)
{
    if (n < 0)
        return 0;

    if (n < joystickPolls.Num())
    {
        action = joystickPolls[n].action;
        value = joystickPolls[n].value;
        return 1;
    }

    const auto axis = n - joystickPolls.Num();

    if (!axesReported() || axis >= MAX_JOYSTICK_AXIS)
        return 0;

    action = J_AXIS_MIN + axis;
    value = (int) (idMath::ClampFloat(-1.0f, 1.0f, reportedAxis(axis)) * 32767.0f);

    return 1;
}

void Sys_EndJoystickInputEvents()
{
    joystickPolls.SetNum(0, false);

    // The last pad has gone and its zeros have now been read.
    if (pads.empty())
    {
        memset(padAxes, 0, sizeof(padAxes));
        reportPadAxes = false;
    }
}
