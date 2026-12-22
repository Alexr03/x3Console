<p align="center"><img src="docs/x3console-title.png" alt="x3Console" width="860"></p>

<p align="center">
  <a href="https://github.com/Alexr03/x3Console/releases/latest"><img src="https://img.shields.io/github/v/release/Alexr03/x3Console?color=008cff&label=download" alt="Latest release"></a>
  <img src="https://img.shields.io/badge/game%20build-any-008cff" alt="Any game build">
  <img src="https://img.shields.io/badge/license-MIT-008cff" alt="MIT licence">
</p>

x3Console is a console inside the game: press **F8** and it drops from the top of the screen, with
the game's log and every mod's log live in their own colours, and a line for typing commands. It is
one DLL: no script extender, nothing else to install.

<p align="center"><img src="docs/x3console-console.png" alt="The console over the game, showing the game log and mods' logs" width="860"></p>

## What it does

When a mod misbehaves, the answer is in a log file: the game's, or one of a dozen in the mods
folder. Reading them means leaving the game. x3Console puts them all in one place, in the game.

- **Every log, live.** The game log, every `.log` in the mods folder and its folders one level
  down, and whatever mods print to it directly. ANSI colours are kept: 16, 256 and RGB.
- **Show or hide each mod.** Tick mods on and off in the Mods menu, the game's log among them, with
  a count of each mod's errors beside its name.
- **Find and filter.** Find text, or show only warnings and errors, or only errors.
- **A command line.** Commands complete as you type, show what they take, and keep a history.
- **Your own line format.** Five presets, or write your own and watch the lines follow as you type.
- **Copy, save, open.** The lines that show go to the clipboard or a text file; a mod's log opens
  in your editor.
- **Mouse and keys.** The console draws its own cursor, and the mouse and the keys stay out of the
  game while it is open. Other programs' hotkeys (ShareX, recorders, voice chat) and Windows-key
  shortcuts still work.
- **For mod authors.** One header gives your mod its own commands, coloured output, and buttons in
  its own menu in the console.

## Examples

Each mod has a row: press it to show or hide its lines. The menu beside it shows only that mod,
opens, copies or saves its log, and holds whatever buttons the mod added itself.

<p align="center"><img src="docs/x3console-mods.png" alt="The Mods menu, with a mod's own menu beside it" width="860"></p>

Settings: text size and height are sliders, the rest are switches and choices.

<p align="center"><img src="docs/x3console-settings.png" alt="The Settings menu" width="860"></p>

"Edit the line format" puts the format in the command line. The lines above follow as you type;
Enter keeps it.

<p align="center"><img src="docs/x3console-format.png" alt="A line format being typed, the lines already laid out by it" width="860"></p>

## Install

1. Download the zip from [Releases](https://github.com/Alexr03/x3Console/releases/latest) and unzip it.
2. Drag `x3Console.dll` into your runner's mods folder (make the folder if it is not there):
   - Vodka 0.7.0 and later: `mods` beside `vodka.exe`.
   - larp, and Vodka before 0.7.0: `%LOCALAPPDATA%\larp\mods`.
3. Start the game and press **F8**.

To update, drag the new `x3Console.dll` over the old one; your settings in `x3console.ini` stay.
To remove x3Console, delete `x3Console.dll`, and `x3console.ini` and `x3console.log` beside it.

x3Console uses no addresses of the game, so it does not depend on the game's build.

## The console

Along the top is a bar of buttons. Click one, or with nothing typed press Tab to go along them
(Shift+Tab back, or Left and Right) and Enter to press the one you are on.

| Button | Does |
| --- | --- |
| Game | Open the mods folder, open the game log, exit the game |
| Mods | Show or hide each mod's lines; each mod's own menu is beside it |
| Level | All lines, warnings and errors, or errors only |
| Clear | Empties the console |
| Settings | Text size, height, free the mouse, draw in the game, line format, time format |
| x3Console (top right) | Opens this page |

In an open menu the keys work too: Up and Down move, Enter presses, Right goes into a mod's menu, Left or Esc comes out.
Left and Right move a slider.

| Key | Does |
| --- | --- |
| F8 | Open or close (Esc also closes) |
| Enter | Run the typed command |
| Tab | Complete the command being typed; with nothing typed, go along the bar's buttons |
| Up, Down | Earlier commands |
| PgUp, PgDn, Home, End, mouse wheel | Scroll; oldest and newest |
| Ctrl+Up, Ctrl+Down | Shorter, taller; or drag the bottom edge |
| Ctrl+Plus, Ctrl+Minus | Larger, smaller text |
| Ctrl+F | Start a find: type the words, press Enter |
| Ctrl+L | Clear the console |
| Ctrl+C, Ctrl+S | Copy or save the lines that show |
| Ctrl+A | Select the typed line; then Ctrl+C copies it, Ctrl+X cuts it, typing replaces it |
| Ctrl+V | Paste |
| Ctrl+Backspace | Delete the last word |

While the console is open, these keys do not reach the game.

| Command | Does |
| --- | --- |
| `help` | Lists every command, the mods' ones too |
| `find [text]` | Only lines holding the text; alone, all again |
| `source [mod]` | Only one mod's lines (`game`, `x3gps`, ...); alone, every mod's |
| `level [all\|warn\|error]` | Only warnings and errors, or only errors |
| `format <preset-or-format>` | The line format: a preset's name, or words of `{mod} {time} {level} {text}` |
| `copy`, `save` | The lines that show, to the clipboard or to `x3console-<time>.txt` in the mods folder |
| `press <mod> <button>` | Presses a button a mod added to its menu |
| `mods`, `gamelog`, `quit` | Open the mods folder, open the game log, close the game |
| `clear` | Empties the console |
| `mouse` | Turns Free the mouse over: the mouse is the console's while it is open, or stays with the game. `mouse on` and `mouse off` set it |
| `mouse info` | Writes where the cursor is, and what holds or hides it, to `x3console.log` |

### Line formats

| Preset | Format | A line looks like |
| --- | --- | --- |
| full | `[{mod}] {time} {level} {text}` | `[game] 20:14:05 WARN audio: device changed` |
| level | `[{mod}] [{level}] {text}` | `[game] [WARN] audio: device changed` |
| time first | `{time} [{mod}] {level} {text}` | `20:14:05 [game] WARN audio: device changed` |
| compact | `[{mod}] {text}` | `[game] audio: device changed` |
| text only | `{text}` | `audio: device changed` |

Your own format is any words holding the four parts, with whatever you like around them:
`format {time} <{mod}> {text}`. A word whose part a line lacks (no time, no level) is left out of
that line. The time format is a setting of its own: whole, short (`20:14:05`) or none.

## Settings file

The console saves to `x3console.ini`, beside the DLL (it makes the file when you first change a
setting). You can edit it by hand; it is read when the game starts.

| Setting | Default | Meaning |
| --- | --- | --- |
| `open_key` | 119 | The key that opens the console, a [Windows virtual-key number](https://learn.microsoft.com/windows/win32/inputdev/virtual-key-codes). 119 is F8. |
| `height` | 45 | The console's height, in percent of the game's window. |
| `font_size` | 16 | Text size, in pixels at a 1080-line window. |
| `font` | JetBrains Mono NL | Any installed fixed-width font. The default is inside the DLL. |
| `free_mouse` | 1 | 1 gives the mouse to the console while it is open. 0 leaves it with the game; the console is then worked by keys. To turn it back on without the mouse: Shift+Tab, Enter, Down, Down, Enter, or type `mouse`. |
| `line` | `[{mod}] {time} {level} {text}` | The line format. |
| `time` | 1 | The time format: 0 whole, 1 `HH:MM:SS`, 2 none. |
| `hidden` | | Mods whose lines are hidden, `name\|name`. The Mods menu writes it. |
| `draw_in_game` | 0 | 1 draws the console inside the game's own frames. |
| `game_log` | `%LOCALAPPDATA%\AmericasLauncher\logs\game.log` | The game log to read. |

## For mod authors

Copy [`x3console.h`](include/x3console.h) into your mod. There is nothing to link, and every call does
nothing when x3Console is not installed.

```c
#include "x3console.h"

static void heal(const char* args, void* user) { /* args is what was typed after "heal" */ }
static void open_menu(const char* args, void* user) { /* set a flag your tick reads */ }

x3console_register("heal", "[amount]", "restores health", &heal, NULL);
x3console_add_button("mymod", "Open the menu", &open_menu, NULL);
x3console_print("mymod", "\x1b[32mready\x1b[0m");   // UTF-8, ANSI colours
x3console_run("find error");                          // run a line as if typed
```

- A mod that already writes a `.log` in the mods folder shows up with no code at all.
- `x3console_register`'s second argument names what the command takes, one word each
  (`<x> <y> [speed]`): the console shows it while the player types.
- `x3console_add_button`'s first argument is your mod's name as the console lists it: its log
  file's name without `.log`, or any one word if it has no log.
- Your functions are called on x3Console's thread, **not the game's tick**. If one calls natives or
  touches game state, queue the work for your own tick.
- A function that faults is reported in the console and does not take the game with it.
- Mods load in name order. If yours loads before `x3Console.dll`, register on your first tick, not
  in `DllMain`.

## Good to know

- **Levels are read from the line.** A line's level is the level word on it in capitals (`WARN`,
  `ERROR`); a line without one counts as an error if it speaks of an error, failure, exception,
  panic or crash.
- **Of a log that already exists, the last 256 KB is read.** The console holds the newest 5,000 lines.
- **It is a window over the game's.** A capture of the game alone does not show it, and exclusive
  full screen may hide it. Tabbed out, it stays on the game, under the program in front.
- **Drawing in the game is new.** With "Draw in the game" on (from the next start) the console
  hooks the game's frame itself and is drawn in it, with no other mod needed. It has been seen on
  the loading screen and not yet in the world with frame generation on. When no frame carries the
  console it shows in its window as before, and `x3console.log` says why.
- **Mouse input.** In the world the runner holds and hides the system's cursor, so the console
  draws its own. With TrueKeys installed, the console holds TrueKeys' mouse input while it is open
  and gives it back on closing. Neither has been tried in the game yet.
- **F8 and the runner.** The runner uses F8 for its vehicle auto-centre when that is on; the
  console takes the key first. Change `open_key` if you use it.
- **Its own log.** `x3console.log` beside the DLL is started again each run and shows in the
  console as `[x3console]`.

## Build it yourself

Needs CMake and Visual Studio's C++ tools.

```powershell
cmake -S . -B build -A x64
```

```powershell
cmake --build build --config Release
```

```powershell
ctest --test-dir build -C Release
```

The DLL is `build\Release\x3Console.dll`. The tests cover the line parsing and formats, the
interface for mods, and the frame hook against a Direct3D 12 swap chain of the test's own.
`scripts\make-images.ps1` draws the pictures above with the built DLL and made-up log lines, no
game needed.

## Releases

Set the version in `CMakeLists.txt`, add its section to `CHANGELOG.md`, and push a branch named
`release/<version>`. The workflow builds the DLL and publishes `x3Console-v<version>.zip`.

## Licence

MIT. The font inside the DLL is JetBrains Mono NL, under the SIL Open Font License 1.1
([assets/fonts/OFL-JetBrainsMono.txt](assets/fonts/OFL-JetBrainsMono.txt)). The title picture is
set in Chakra Petch and Barlow, both under the same licence.
