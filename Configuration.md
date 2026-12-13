# Configuration

This document explains some dhewm3-specific configuration options.

For general Doom3 configuration see for example [this list of CVars](https://modwiki.dhewm3.org/CVars_%28Doom_3%29)
and [this list of Console Commands](https://modwiki.dhewm3.org/Commands_%28Doom_3%29).

**CVars** are set by entering `cvarName value` in the console, for example `com_showFPS 1`.  
They can also be set as commandline arguments when starting dhewm3, for example `./dhewm3 +set r_fullscreen 0`.

Just entering a CVar's name (without a value) will show its current value, its default value
and a short description of what it does.

Starting dhewm3 with the commandline argument `-h` (for example `dhewm3.exe -h`) will show some
useful commandline arguments, for example how to tell dhewm3 where the game data can be found on your system.

## dhewm3 Settings Menu

dhewm3 has an advanced settings menu, built with [Dear ImGui](https://github.com/ocornut/imgui)
(drawn on this fork through imgui-eacp), with many settings that the main menu doesn't
offer, including a *Control Bindings* menu that supports as many keys per command as you want and is
fully navigable with keyboard or mouse.

Unless you have already bound your `F10` key to something else, it will open this menu.  
If you `F10` key is already in use, you can either unbind it (in the old Options -> Controls menu),
or open the dhewm3 settings menu by entering `dhewm3Settings` in the console - within that menu,
you can also bind opening it to any other key.

*By the way:* An especially nice feature of the dhewm3 Settings Menu is that you can **open it while
your're in the game**. The game is be paused (if you're playing Single Player) but is still on the
screen, so you **when you modify *Video Options* like *brightness* you can see the effect in realtime**!
Is this cool or what? B-)

More information for *using ImGui menus with **keyboard and/or mouse*** can be found
[here](https://github.com/ocornut/imgui/blob/v1.90.7/imgui.cpp#L126)

## The Console

Like most id Software games from Quake 1 on, Doom3 has a console that allows entering commands 
and setting Console Variables ("CVars"), often for advanced configuration or to aid development,
see also https://modwiki.dhewm3.org/Console.  

Unlike in original Doom3, in dhewm3 the console is always available (no need to set `com_allowconsole 1`
or similar), and **can be opened with the key combination `Shift + Esc`**.  
The classic "console key" (the one between `Esc`, `Tab` and `1`) should also still work with
most keyboard layouts. However you can disable that, so you can bind that key like any other key
(for example to select the chainsaw), by setting `in_ignoreConsoleKey 1`.

## Using Gamepads

On this fork gamepads come from eacp's `GameInput`: GameController on macOS, XInput on
Windows, evdev on Linux and the browser's Gamepad API in the web build. What the game does
with them is upstream's (below), with these differences:

* **Default bindings**: when a gamepad connects and nothing at all is bound to it, it gets
  the bindings of `base/gamepad.cfg` (`gamepad-d3xp.cfg` with `fs_game` `d3xp` or `d3le`),
  so it works without a config to `exec` (a browser has no `base/` folder to put one in).
  A single gamepad binding of your own and nothing is changed; the console says when it
  happens. Change them in Settings -> Controls.
* The pad's buttons are named by position, so the layout (`joy_gamepadLayout -1`) comes from
  the controller family eacp detects for the pad that connected last: Xbox (and unknown
  pads), PlayStation or Nintendo. PS2/3 controllers are not told apart from PS4/5 ones.
* No rumble, and no paddles or extra buttons (`JOY_BTN_MISC1`, `JOY_BTN_*PADDLE*`): eacp
  reports the fifteen standard buttons and six axes.
* **In the browser**: only pads the browser maps to the W3C "standard" layout are used
  (nearly every Xbox, PlayStation and Switch Pro controller in Chrome, Edge and Firefox).
  A browser shows a pad to the page only after one of its buttons was pressed while the
  page was open, so press any button once the game runs; that first press only wakes
  the pad up and does nothing in the game. The page says when a pad connects.
  The web build's on-screen touch stick sends the same left-stick axes and keys
  (`JOY_STICK1_UP`, `JOY_STICK1_DOWN`, `JOY_STICK1_LEFT`, `JOY_STICK1_RIGHT`), so
  `joy_deadZone` (default `0.25`) applies to it too, and either moves the player.

The rest is as upstream:

* The `Start` button (`+` on Nintendo gamepads, `Options` on PlayStation 4/5 controllers) acts
  like the Escape key, so it **opens/closes the menu** and can not be bound. The Home button
  is not used at all.
* In **menus**, either stick moves the cursor, and the button bound to *attack* acts like the
  left mouse button, as do the lower and upper face buttons (`A` and `Y` on Xbox controllers).
  The DPad is the arrow keys and the left trigger is Enter. In the PDA and the GUIs in the
  world, the lower and upper face buttons click.
* The Settings menu (F10, or *dhewm3 Settings* in the main menu) can be navigated with the
  pad, and its Controls tab binds pad buttons, sticks and triggers like keys.
* Several gamepads act as one.
* `in_useGamepad 0` turns gamepads off. `joy_deadZone`, `joy_triggerThreshold`,
  `joy_pitchSpeed`, `joy_yawSpeed`, `joy_invertLook`, `joy_gammaLook`, `joy_powerScale`,
  `joy_dampenLook` and `joy_gamepadLayout` tune them, as on upstream dhewm3: see
  [its Configuration.md](https://github.com/dhewm/dhewm3/blob/master/Configuration.md#using-gamepads),
  which also lists what `gamepad.cfg` binds and the `JOY_*` names to use with `bind`.

## Screenshot configuration

Doom3 always supported taking screenshots, but dhewm3 (from 1.5.3 on) supports using different
formats than TGA.  
This can be configured with the following CVars:

- `r_screenshotFormat` What format screenshots should be in:
  `0` = TGA (default), `1` = BMP, `2` = PNG, `3` = JPG
- `r_screenshotJpgQuality` Quality when using JPG screenshots (`1` - `100`). Lower value means smaller
   image file but worse quality (default is `75`)
- `r_screenshotPngCompression` Compression level when using PNG screenshots (`0` - `9`). Higher levels
  generate smaller files, but take noticeably longer; `3` (the default) seems to be a good compromise.

## Other CVars added in dhewm3

- `com_disableAutoSaves` if set to `1`, no Autosaves are created when starting a level, and when
  restarting a level no attempt to load one will be made. Defaults to `0` (Autosaves *are* created)
- `com_numQuicksaves` how many Quicksaves to keep - when creating a Quicksave, the oldest one gets
  overwritten. Defaults to `4`

- `g_hitEffect` if set to `1` (the default), mess up player camera when taking damage.
   Set to `0` if you don't like that effect.

- `m_invertLook` allows inverting mouse look: `0`: don't invert (this is the default),
  `1`: invert up/down (flight controls), `2`: invert left/right, `3`: invert both directions

- `in_allowAlwaysRunInSP` Allow always run (`in_alwaysRun`) and toggle run (`in_toggleRun`) in
  Single Player as well - keep in mind you may run out of stamina!

- `in_nograb` if set to `1`, the mouse isn't grabbed when ingame. Not overly useful for normal playing,
  but very useful for debugging. Default is `0`.

- `in_namePressed` if set to `1`, the currently pressed key/button (on keyboard/mouse)
  is printed to the console - useful when setting key-bindings in the console or a config. Default is `0`.

- `in_kbd` allows you to set your keyboard layout so the console key works better.
  `auto` (the default) detects it from the current layout.
- `in_tty` tab completion and history for input from the **terminal** (on Unix-likes, like Linux, macOS, BSD, ...)
- `in_touchControls` whether the on-screen touch controls are shown, decided at run time:
  `-1` (the default) **Auto**, where the device's primary pointer is a finger (eacp's
  `Graphics::primaryPointerIsTouch()`: always on iOS; in a browser a coarse primary pointer,
  so a phone or a tablet and never a desktop, touch screen or not), `0` **Off**, `1` **On**
  (on a desktop browser they work with the mouse). Archived like any other setting. The
  web page's *Touch* button (next to *Full screen*), the Quick Start panel (F8) and
  `?touch=1`, `?touch=0` or `?touch=auto` in the page's address set it too, and it takes
  effect at once. The cvar exists on every platform, but only the web build and iOS draw
  on-screen controls; in the desktop apps it has nothing to show, and the Quick Start
  panel's row is greyed out, saying so.

- `r_fullscreenDesktop` configures fullscreen windows (when `r_fullscreen` is `1`).  
  `0`: "real"/"exclusive" fullscreen mode, might switch screen resolution  
  `1`: "desktop" fullscreen mode, which keeps desktop resolution and is more like a borderless fullscreen window
- `r_windowResizable` if set to `1` (the default), the dhewm3 window (when in windowed mode..)
   can be freely resized.

  *On this fork the window is eacp's and none of the three above reaches it yet: the window
  is created at a fixed size, in windowed mode, and cannot be resized or made fullscreen
  from the console. The cvars are kept because they archive, and because the window
  parameters are an open eacp gap (gap 8 in the port's plan, `git show b2212f9:plan.md`).*

- `r_useSoftParticles` Soften particle transitions when player walks through them or they cross solid geometry.
   Needs r_enableDepthCapture. Can slow down rendering! `1`: enable (default), `0`: disable.
   Not implemented on this fork: the soft-particle program is the one piece of the
   renderer that was not ported (`git show b2212f9:plan.md`, §8), so particles have hard edges whatever
   this is set to.
- `r_enableDepthCapture` Enable capturing depth buffer to texture. `0`: disable, `1`: enable,  
  `-1`: enable automatically (if soft particles are enabled; the default).   
   This can be used in custom materials with the "_currentDepth" texture.
- `r_gammaInShader` If set to `1` (the default), gamma and brightness are applied in shaders
   instead of using hardware gamma. May cause visual glitches with some mods like Sikkmod.
- `r_useCarmacksReverse` Use Z-Fail ("Carmack's Reverse") when rendering shadows (default `1`).
   On this fork only `1` is implemented, and setting it to `0` warns once and keeps drawing
   Z-Fail shadows.
- `r_scaleMenusTo43` Render full-screen menus in 4:3 by adding black bars on the left/right if necessary (default `1`)
- `r_supportNoSpecular` Allow using the "nospecular" parm of lights under certain circumstances. If set to:
    - `0` "nospecular" will always be ignored, as it's the case in Vanilla Doom3
    - `1` "nospecular" is always used, even in old maps where it changes what they look like
    - `-1` (the default) "nospecular" is only used in (new) maps that explicitly enable it
      by setting `"allow_nospecular" "1"` in the worldspawn, existing maps continue to ignore it

- `image_usePrecompressedTextures` can now also be set to `2`.
    - `1` Use precompressed textures (.dds files), no matter which format they're in
    - `2` Only use precompressed textures if they're in BPTC (BC7) format, which has better quality
      than the old ones shipped with Doom3 that use S3TC/DXT. If no BPTC/BC7 (or uncompressed) .dds file
      is found, fall back to uncompressed .tga. Especially useful when using high-res texture
      packs that use BC7 compression.
    - `0` Don't use precompressed (.dds) textures but the uncompressed ones (.tga)
- `image_useCompression` can now also be set to `2`.
    - `1` When loading an uncompressed (.tga) texture, let the GPU (driver) compress it to S3TC/DXT
      so it uses less VRAM (Video memory on the GPU) but doesn't look as good as leaving it
      uncompressed or using precompressed textures, if available.  
      **Note:** IMHO this only makes sense together with `image_usePrecompressedTextures 1`,
      so .dds textures are preferred (they should have better encoding quality than what the GPU
      driver produces on the fly *and* load faster) and only if a texture doesn't exist as .dds,
      the uncompressed TGA is loaded and then compressed on upload.
    - `2` When loading an uncompressed (.tga) texture, let the GPU (driver) compress it to BPTC/BC7
      (if the GPU supports it). Has better quality than S3TC/DXT but loading textures might take longer.  
      *Probably only makes sense with high-res texturing packs that don't use BPTC/BC7, because
      if your GPU supports BPTC, it most probably has enough VRAM for the uncompressed original TGA
      textures, which look at least as good, but for high resolution textures saving VRAM by
      compressing on load can help)*.
    - `0` Don't compress uncompressed textures when loading them - best quality, but uses more VRAM.

- `fs_gameDllPath` If set, game DLLs will be searched in that directory before the other
   standard places (like next to the executable). Especially useful for developing/debugging mod DLLs
   (you can just set `fs_gameDllPath` to the build dir, no need to copy the DLL/.so/.dylib)

The sound cvars below are named after OpenAL, but only `s_alHRTF` and `s_alOutputLimiter`
are OpenAL-only: they apply only to the OpenAL sound backend
(`-DDHEWM3_SOUND_BACKEND=OpenAL`) and do nothing with the default MakeASound backend.
`s_alReverbGain` and `s_scaleDownAndClamp` apply to both.

- `s_alReverbGain` reduce strength of the (EAX-like) reverb effects - OpenAL's EFX reverb, or
  the MakeASound backend's software EAX reverb - `0.0` - `1.0` (default `0.5`)
- `s_alHRTF` (OpenAL backend only) Enable [HRTF](https://en.wikipedia.org/w/index.php?title=Head-related_transfer_function)
   for better surround sound with stereo **headphones**. `0`: Disable, `1`: Enable, `-1`: Let OpenAL decide (default).  
   *Note* that OpenAL may automatically enable HRTF when it detects headphones, and it can happen that
   it detects regular stereo speakers as headphones (when they're plugged into a jack that's somehow
   labeled as headphone jack) - in that case you'll want to explicitly disable it.
   The *Audio Options* tab of the [dhewm3 Settings Menu](#dhewm3-settings-menu) shows OpenAL Info,
   including the current HRTF state (if supported by your OpenAL version).
- `s_alOutputLimiter` (OpenAL backend only) Configure OpenAL's output-limiter which temporarily reduces the overall volume
  when too many too loud sounds play at once, to avoid issues like clipping. `0`: Disable, `1`: Enable, `-1`: Let OpenAL decide (default)
- `s_scaleDownAndClamp` Clamp and reduce volume of all sounds to prevent clipping (or, with the
  OpenAL backend, temporary downscaling by OpenAL's output limiter) (default `1`)

- `imgui_scale` Factor to scale ImGui menus by (especially relevant for HighDPI displays).
  Should be a positive factor like `1.5` or `2`; or `-1` (the default) to let dhewm3 automatically
  detect an appropriate factor.
