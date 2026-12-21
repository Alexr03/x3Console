# Changelog

## 0.1.1

- Other programs' hotkeys work while the console is open: ShareX's Ctrl+Shift+C and the like, and
  anything with a Windows key held. Before, the console swallowed them along with the typing.
- Free the mouse can no longer lock you out: `mouse` turns it over from the command line (`mouse on`,
  `mouse off` set it; the old cursor report is now `mouse info`),
  turning it off says how to turn it back on, and after a click on it Enter turns it back.

## 0.1.0

The first version.

- F8 drops a console from the top of the game: the game log and every mod's log, live, in their colours.
- A bar of buttons with keys: Game, Mods, Level, Clear, Settings.
- Show or hide each mod's lines; find, level filter, copy and save.
- A command line with completion, argument hints and history.
- Line formats: five presets, or your own, edited in the console with the lines following as you type.
- For other mods: commands, printing, and buttons in the mod's own menu, through one header.
- Optional: drawn inside the game's own frames.
