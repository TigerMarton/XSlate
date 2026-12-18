# Sleep-screen agenda cards

Any `.xapp` with the `storage` permission can show a small card on the sleep screen (default screens and, with this
fork, also custom / cover pictures).

```c
int32_t sys_set_sleep_agenda(const char* text);   // 1 = written, 0 = failed (no storage permission, SD error)
```

- `text`: plain text, up to 12 lines and 512 bytes in total. Lines are separated by `\n`. The first line is drawn bold
  (use it as the heading). Empty lines are skipped. Long lines are cut to the card width.
- `sys_set_sleep_agenda("")` removes the app's card.
- The host stores the text in `/.crosspoint/sleep-agenda/<app id>.txt`. Each app has its own file, so apps never
  overwrite each other.
- On sleep, every card is read (files sorted by name, at most 4 cards, plus the legacy
  `/.crosspoint/sleep-agenda.txt` if present) and stacked from the bottom of the screen, 8 px apart. A card that does
  not fit above the logo (default screen) loses its last lines; cards that still do not fit are dropped.
- Write the text again whenever it changes. The file stays on the SD card until the app clears it, so call
  `sys_set_sleep_agenda("")` when the user turns the feature off. Deleting an app does not remove its card file.
- Keep lines short (about 40 characters at the small font).

Example: `Fri 18 Dec - as of 12:58\n12:00 - Lunch\n[ ] Pay rent\nTomorrow: 18:00 - Gym\n`
