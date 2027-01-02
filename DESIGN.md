# Design

How the window of Bloodbrick looks and speaks, and why. Read it before adding or changing anything a person sees.

The values live in the code: sizes and colors at the top of [`app/src/view.blood`](app/src/view.blood), faces in [`app/src/typeface.blood`](app/src/typeface.blood). The tables here repeat them, and `node scripts/check-design.mjs` fails when they differ. To change a value, change it in both.

## Principles

1. **The house is the brightest thing in the window.** The app is an instrument around it: dark, quiet and still. If a panel draws the eye before the house does, it is wrong.
2. **Everything lines up.** A few sizes, used everywhere. A new size needs a reason that the existing ones cannot meet.
3. **What can be used looks different from what can only be read.** A box to type in has the brightest line, a button a quieter one, a card the quietest, and a figure sits in a well without any.
4. **Color means something.** Cyan is what is chosen or the one thing to do next. Red is danger, amber needs a look, green is fine. No color is there to decorate.
5. **Say it in the words of someone building a house.** "Bathroom floor", never `room.bath.floor`.
6. **Nothing is lost by a click.** What cannot be undone asks first, in its place and not in a window on top. Everything else can be undone.
7. **It answers at once.** Slow work goes to the background and says what it is doing. The window never freezes.

## Color

Only dark. Name a color by what it is for, never by its number.

### Surfaces, from the darkest

| Name | Value | For |
|---|---|---|
| `STAGE_BG` | `#101214` | Behind the 3D view |
| `BG_RAIL` | `#14171a` | Wells: fields, figures, the rail of a choice |
| `BG_CHROME` | `#1b1e22` | Bars and panels |
| `BG_SOFT` | `#1f2327` | A quieter card, or a card inside a card |
| `BG_CARD` | `#24282d` | Cards and secondary buttons |
| `HOVER` | `#2d3238` | Under the pointer, over a card |
| `PRESSED` | `#363c43` | While pressed, over a card |

Over a panel the hover is `BG_RAIL`.

### Lines

| Name | Value | For |
|---|---|---|
| `BORDER` | `#31363c` | Cards |
| `BORDER_STRONG` | `#4a5159` | Buttons, the chosen one of a few, and the line between panels |
| `CONTROL_EDGE` | `#6b737c` | What is typed in or ticked |

### Text

| Name | Value | For | Contrast on a card |
|---|---|---|---|
| `INK` | `#e9ebed` | What matters | 12.4 |
| `SOFT` | `#a9b0b8` | What explains it | 6.8 |
| `FAINT` | `#8b939c` | Labels of groups, places, examples in an empty box | 4.8 |

Text needs a contrast of at least 4.5 with what is behind it, and the edge of a control at least 3. `FAINT` is the limit: nothing that is read is dimmer.

### Meaning

Each one has a `_SOFT` for the background and an `_EDGE` for the line around it.

| Name | Value | For |
|---|---|---|
| `ACCENT` | `#3ab8ff` | What is chosen, and the main button |
| `ON_ACCENT` | `#0e1417` | Text on the accent |
| `OK` | `#4cc38a` | It passes |
| `WARN` | `#e5b454` | It needs a look |
| `DANGER` | `#ff7366` | An error, or something that is deleted |
| `BRAND` | `#c2412d` | The brick of the mark, and nothing else |

- One main button at most in each place. If two seem to need it, one of them is secondary.
- Color never says it alone: put a word or a sign with it.

### Over the drawing

| Name | Value | For |
|---|---|---|
| `SELECTED` | `#1f6feb` | What is selected on the plan |
| `GHOST` | `#e8710a` | Where it would go |
| `GLASS` | `#171513` | The dark glass over the 3D view while walking |

## Type

**Inter** for text and **IBM Plex Mono** for figures, so that digits line up. Both travel inside the program and look the same on Linux and Windows. Name a face by its slot, never `ui.FACE_*`, which are those of the system.

| Slot | Face |
|---|---|
| `FACE_TEXT` | Inter Regular |
| `FACE_TEXT_MEDIUM` | Inter Medium: buttons |
| `FACE_TEXT_STRONG` | Inter SemiBold: titles and what is chosen |
| `FACE_FIGURES` | IBM Plex Mono: measures, prices, counts and codes |

| Name | Points | For |
|---|---|---|
| `PT_SMALL` | 11 | Labels, captions and small controls |
| `PT_BODY` | 12 | What is read and what is pressed |
| `PT_LEAD` | 13 | What leads a card or the window |
| `PT_TITLE` | 15 | The title of a panel or a page |
| `PT_FIGURE` | 22 | What the house costs, and nothing else |

The styles of text are already made in `look`: `k.title`, `k.strong`, `k.ink`, `k.soft`, `k.small`, `k.faint`, `k.eyebrow` for the label of a group, and `k.num` for a figure. The fonts are in `app/assets/fonts`; after changing one, run `node scripts/fonts.mjs`.

## Space and shape

| Name | Points | For |
|---|---|---|
| `SP_2` | 2 | A value and its caption |
| `SP_4` | 4 | The rows of a list, and a label and its field |
| `SP_8` | 8 | Things side by side, and one card and the next |
| `SP_12` | 12 | Inside a panel (`PAD_PANEL`) |
| `SP_16` | 16 | Small marks such as the box of a check, and a break between groups |
| `SP_24` | 24 | Around the only thing of an empty page |
| `R_MARK` | 2 | Corners of marks and chips |
| `R_CONTROL` | 3 | Corners of what is pressed or typed in |
| `R_CARD` | 4 | Corners of what holds other things |
| `LINE` | 1 | Every line |
| `LINE_BOLD` | 1.5 | Signs, and the box of a check |
| `H_CONTROL` | 28 | Height of a control |
| `H_CONTROL_SM` | 24 | The same where several share a row |
| `PIN` | 20 | A numbered pin over the 3D view |
| `SIDE` | 320 | Width of the side panel |
| `TOP` | 48 | Height of the top bar |

- A panel keeps 12 to its edge and a card 8 (`PAD_CARD`). Text lines up on those two edges.
- What belongs together is nearer than what does not. Prefer space to a line, and a line to a box.
- A control is never narrower than it is tall.
- No shadows and no gradients. A surface is told from another by its tone and its line.

## Pieces

Build with these before writing a new style. They are in `app/src/view.blood`.

| Piece | For |
|---|---|
| `card`, `soft`, `toned_card` | What goes together; the quieter one; the one that says how something went |
| `section` | The label over a group of cards |
| `tile`, `stat_tile` | A figure that is only read |
| `chip` | A state or a count |
| `pills` | A choice among a few |
| `button`, `small_button`, `wide_button` | `Primary`, `Secondary`, `Ghost` for what is seldom used, and `Danger` |
| `sign_button`, `sign_mark` | An action without a word |
| `field_st` | A box to type in |
| `check` | Something that is on or off |
| `meter`, `progress` | How much of something |
| `toolpill_st` | A text with its small buttons, floating over the view or in a bar |
| `note_st` | One line of a list of messages |

A side panel is a column with `PAD_PANEL` around and `SP_8` between its cards. The title goes above what scrolls, then `section` labels over groups of cards.

**Signs** are drawn in `sign`, on a grid of 16 with a line of 1.5 and round ends. Never use a character or an emoji as an icon: it changes from one computer to another. A sign without a word always has a label for who cannot see it.

**States.** Everything that is pressed changes under the pointer (`hover_bg`). What cannot be used now is dimmed and stays in its place. What is empty says what will appear there and how to start.

## Words

- Short and plain. Sentence case: "Go back to here", not "Go Back To Here". Labels of groups are the only capitals.
- A button says what it does: "Rename", "Delete", never "OK" or "Yes".
- An error says what happened and what to do: "There is already a house called Beach."
- Units always: `12.40 m²`, `€208,402`, `+€210`. Meters, with two decimals.
- Names and materials in words, never ids.

## The 3D view

- **Realistic** has materials, sun, sky and shadows. **Drawing** has clean lines and flat tones, to read the shape. Both show the same house.
- What floats over the view is small, near an edge and on dark glass. The center belongs to the house.
- What marks a point of the house, such as a pin, is drawn by the graphics card in the same frame as the house (`pins_in_sight`). The interface is written again only now and then while the view moves, and would trail behind.
- While the view moves it may lose sharpness, never smoothness. When it stops, it is drawn in full.

## Before finishing

- Only names from the tables: no loose number or color.
- Look at a real picture of the window, also at 1280 × 800 and with long names.
- Use it with the keyboard: Enter accepts and Escape goes back.
- `node scripts/check-design.mjs`.
