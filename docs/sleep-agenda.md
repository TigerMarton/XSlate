# Sleep-screen cards

Any `.xapp` with the `storage` permission can show cards on the sleep screen (default screens and, with this fork, also
custom / cover pictures).

```c
int32_t sys_set_sleep_agenda(const char* text);   // 1 = written, 0 = failed (no storage permission, SD error)
```

- `text`: plain text, up to **24 lines and 1536 bytes**. Lines are separated by `\n`. Empty lines are skipped. Long
  lines are cut to the card width. `sys_set_sleep_agenda("")` removes the app's card.
- The host stores it in `/.crosspoint/sleep-agenda/<app id>.txt`, one file per app, so apps never overwrite each
  other. Write again whenever the content changes; call `sys_set_sleep_agenda("")` when the user turns the feature off.
  Deleting an app does not remove its card file.
- On sleep every card is read (at most 8 files, 6 drawn, plus the legacy `/.crosspoint/sleep-agenda.txt`), sorted by
  `order` and then by file name. A card that does not fit loses its last lines; a card that still does not fit is
  dropped.

## Style line (optional)

If the first line starts with `@sleep`, the rest of it is `key=value` options, separated by spaces. Unknown keys are
ignored, so apps can add new ones safely.

| key | values | default | meaning |
|---|---|---|---|
| `size` | `small` `medium` `large` | `small` | text size of the card |
| `pos` | `bottom` `top` | `bottom` | stack from the bottom or the top edge (on the default screen the logo is kept clear) |
| `frame` | `box` `none` `rule` | `box` | rounded border, nothing, or one line on the edge that faces the content |
| `align` | `left` `center` | `left` | text alignment |
| `title` | `bold` `plain` | `bold` | first line bold (when it has no marker of its own) |
| `panel` | `on` `off` | `on` | white panel behind the card on pictures (off = text straight on the picture) |
| `lines` | 1-24 | 24 | most lines drawn |
| `order` | number | 50 | lower numbers are placed first (closest to the edge) |

## Line markers (optional)

- `# text` bold line
- `~ text` small line (the small size, even in a medium or large card)
- `---` thin separator rule
- a TAB inside a line puts the text after it at the right edge (`12:00\tLunch`): good for times, counts, status.

## Example

```
@sleep size=medium pos=bottom
Fri 18 Dec - as of 12:58
12:00 Lunch
[ ] Pay rent
---
~ Tomorrow
~ 18:00 Gym
```

Stock XSlate firmware (without this patch) shows the `@sleep` line as the card's first line and ignores the rest of
the style, so apps that must run on both should leave the line out when they are built for stock.
