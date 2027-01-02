# The touch UI's design language

How `musicos-shell` (`player/frontends/lvgl/`) looks and moves, and where each piece lives. Read it before you add a page or a control.

## Principles

1. **Music first.** Cover, title and artist are the largest things on a page. Technical facts stand beside them in a quiet color.
2. **One accent.** It marks what is playing, what is on, and the one main action of a page. An icon is not colored to decorate it.
3. **Lines and space before boxes.** Rows are separated by a hairline. A raised surface means "press this" or "this sums something up".
4. **The name stays whole.** When a name and a value do not both fit, the value shortens. It scrolls by itself only while nobody touches the screen.
5. **Say what is on.** A menu row or tile shows its state, so that opening it is often not needed.
6. **Everything by finger.** A main target is at least 72 px, which is 6 mm on this panel.
7. **Rest costs nothing.** A page on which nothing changes draws nothing.

## Tokens

A page file holds no color, size, time or easing of its own. It uses these:

| What | Where | Examples |
|---|---|---|
| Colors, by role, for dark and light | `ui/ui_theme.h` | `C_BG`, `C_ELEV`, `C_MUTED`, `C_ACCENT`, `C_ON_ACCENT`, `C_DISABLED` |
| Space, row heights, corners | `ui/ui_theme.h` | `UI_MARGIN` 24, `UI_GAP` 12, `UI_ROW_S/M/L` 56/76/92, `UI_TOUCH` 72, `UI_BUTTON_H` 84, `UI_RADIUS_S/M` 4/6 |
| Text | `ui/ui_fonts.h` | 20, 22, 24, 26, 30 and 38 px; `ui_font_number()` for 112 and 176 px digits |
| Icons | `ui/fonts/gen-icons.py` | outline icons on a 24-unit grid, under the `LV_SYMBOL_*` codes and `UI_ICON_*` |
| Times and easings | `ui/ui_motion.h` | `UI_T_FAST/BASE/SLOW` 120/200/280 ms, `UI_EASE_OUT`, `UI_M_*` for what follows the sound |

To add or change an icon, edit `gen-icons.py` and run it. It needs Python with Pillow. Do not edit `icons.c` or `icons_2x.c`.

## Elements

Each element exists once. Use it instead of styling a bare LVGL object.

| Need | Use |
|---|---|
| Page with header and body | `ui_shell.h` |
| Button, icon button, switch, slider, progress bar, choice, card | `ui_controls.h` |
| Row, slider row, fact row, section label, note, hairline | `ui_rows.h` |
| Name, slider and value on one line | `ui_tune.h` |
| A value that shortens and scrolls | `ui_ticker.h` |
| Summary card, details of a connection | `ui_cards.h` |
| Question with two buttons, toast | `ui_dialog.h`, `ui.h` |
| Surface from the bottom edge; "add to playlist" | `ui_sheet.h`, `ui_pick.h` |
| A page that says one thing: off, failed, connecting | `ui_state.h` |
| Library, playlist, file and queue rows; their places and the pinned heading | `ui_list_row.h`, `ui_rowmap.h` |
| Playback buttons | `ui_transport.h` |
| Volume scale, level meter | `ui_level.h` |
| Number pad, keyboard, one key | `ui_input.h`, `ui_key.h` |
| One step of the signal path | `ui_path_step.h` |
| Progress as a ring | `ui_tick_ring.h` |
| Slide to unlock | `ui_unlock.h` |

## Two renderers, one description

With hardware acceleration on, some pages are also drawn by the GPU. Both versions must look the same:

- List rows: `ui_list_row_draw()` says what a row looks like. LVGL (`ui_list_row.c`) and the GPU (`gpu_row.c`) only paint that.
- Home: `page/` and `ui/gpu_home.c` read the same positions.
- Visualizers: each view draws through a `VisScene` (`visualizer/scene.h`), which goes to the software canvas or to `gpu_draw.c`.

Change the shared description, not one of the painters.

## Motion

- Pick a role from `ui_motion.h`, never a number.
- What follows the sound is set in time, not per frame, so it looks the same at 30 and 60 fps.
- Redraw only what changed, and stop when the screen is dimmed, off or covered.

## Checking a change

- `app/debug_elements.c` has pages with every element in its states. They are the `elements-*` states of `player/scripts/dump-regress.py`. A new element gets a place there.
- Record pictures before and after with `dump-regress.py --shell --fixtures`, also with `--theme light`, with `MUSICOS_LANG=zh_CN`, and with `--height 854` for a `DEVICE=wm1a` build. Add `--gpu` for the GPU versions. Each picture that differs is either intended or a bug.
- Stock fonts are wider than the free ones, and Chinese is often shorter. Check long texts with both.
- Frame rate and processor use have to be measured on a player. The desktop does not show what a texture upload costs there.
