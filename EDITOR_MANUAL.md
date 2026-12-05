# Editor manual

The original editor is a separate executable that you build yourself. It is not included in the game release downloads. It edits block placements and their script values using the game's original keyboard and mouse controls.

## Build and launch

Run these commands from the source checkout. On Windows, use Python and a 32-bit MinGW-w64 GCC/G++ toolchain, as for the game build. Supply your own `Bhunter.bin` in `GAME_DATA` or `build/GAME_DATA`; SDL3 is prepared automatically.

```powershell
python tools/build_editor.py
.\build\editor\BHunter-editor.exe
```

On Linux, use the same 32-bit GCC/G++, SDL3 development libraries, `pkg-config`, and Vulkan runtime required by the game build:

```sh
python3 tools/build_editor.py
./build/linux-x86/editor/BHunter-editor
```

The editor has its own output directory and settings. It needs `GAME_DATA/Bhunter.bin` beside its executable; the build stages that archive for you. It does not need `MUSIC_DATA`.

Launching without `--input` opens the retail `test.lev` from the archive, unless a loose `test.lev` overrides it. The selected block flashes, and the text at the top identifies its model and any script values.

## Open, save, and reopen a level

Choose a save destination when launching:

```powershell
.\build\editor\BHunter-editor.exe --output my-level.lev
```

Press **Ctrl+S** to save. With this command, the file is written to `build/editor/my-level.lev`. Without `--output`, the filename is `edited.lev`. Saving writes a loose LEV file and leaves `Bhunter.bin` untouched.

To continue editing that file, restart the editor with both the input and output paths:

```powershell
.\build\editor\BHunter-editor.exe --input my-level.lev --output my-level.lev
```

`--input` does not change the save destination automatically. Relative input and output paths are resolved inside the asset directory, which defaults to the executable's directory. Absolute paths are also accepted. On Linux, use the same options with `./build/linux-x86/editor/BHunter-editor`.

**Esc or closing the window exits immediately. Save first: there is no autosave, undo, or unsaved-changes prompt.** The footer reports whether the last save succeeded. If saving fails, check that the output directory exists and is writable.

## Camera and selection

The mouse is captured while the editor is focused. Hold **Ctrl** to release mouse capture temporarily.

| Control | Action |
|---|---|
| Move mouse | Orbit around the selected block |
| Hold right mouse button and move vertically | Zoom in or out |
| Hold S and move mouse | Pan the camera; entering pan mode selects the containing segment when an attached object was selected |
| Hold S + left mouse button and move vertically | Pan vertically |
| Hold S + right mouse button and move vertically | Zoom while in pan mode |
| Page Up / Page Down | Cycle through the placement selection order, including attached objects |

A segment is a room or structural block with portals. Other blocks can be attached to a segment. Selection and editing follow these groups rather than selecting objects by clicking them in the viewport.

## Change blocks and placements

| Control | Action |
|---|---|
| Hold left mouse button and move | Move the selection horizontally, snapped to its model's grid |
| Up / Down arrows | Move the selection along Y by one grid step |
| Left / Right arrows | Rotate the selection by a quarter turn; rotating a segment also rotates its attached objects |
| N | Duplicate the selected placement and select the copy; in an empty level, create a block |
| Delete | Delete the selected attached object, or a segment and its attached objects |
| Hold M, move mouse, then release M | Browse the block catalog and replace the selection with the highlighted model |
| Z / X | Reattach the selected attached object to the previous / next segment |
| Ctrl+C | Copy the current segment group into the editor clipboard |
| Ctrl+V | Paste the copied group near the selection |

After duplicating a placement, move the copy to separate it from the original. Replacing a model through the catalog resets its script values to that model's defaults. The group clipboard holds up to 50 placements, including the segment itself, and lasts only for the current editor session.

## Edit script values

Press **F2** to cycle through the selected model's exposed script values. The active value is highlighted. Type **0–9** to enter a replacement number, or start with **Numpad Minus** for a negative value. Press F2 again to move to the next value; cycling past the last value clears the selection. Models without exposed values have nothing to select.

## Options and file limits

| Option | Purpose |
|---|---|
| `--input FILE` | Open a loose LEV placement file |
| `--output FILE` | Set the destination used by Ctrl+S |
| `--asset-dir DIR` | Use a directory containing `GAME_DATA/Bhunter.bin`; also becomes the base for relative LEV paths |
| `--settings-dir DIR` | Store editor settings in a separate, existing directory |
| `--check` | Load and render one hidden frame, then exit without saving |
| `--help` | Print the command-line options and a short controls reference |

For example, validate a saved level without opening an interactive editor window:

```powershell
.\build\editor\BHunter-editor.exe --input my-level.lev --check
```

The editor supports up to 6,000 placements. It loads and saves LEV placements and script values; it does not open or produce `.bhlevel` packages, export navigation caches, author bot-spawn metadata, or edit the underlying BSP models and textures. A saved LEV still needs level packaging before it can be shared as a custom game level. Packaging is maintained separately in local internal tooling, which is not included in the public build tools.
