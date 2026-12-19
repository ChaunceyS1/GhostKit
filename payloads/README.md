# GhostDrop payloads

Drop DuckyScript `.txt` files in this folder. On the Flipper they live at:

```
/ext/ghostkit/payloads/
```

GhostDrop lists every `.txt` here, lets you pick one, confirms, then injects it
over USB HID. Only run payloads against systems you are authorized to test.

## Supported DuckyScript commands

| Command | Notes |
|---|---|
| `REM <text>` | comment, ignored |
| `DELAY <ms>` | pause |
| `DEFAULTDELAY <ms>` / `DEFAULT_DELAY <ms>` | pause inserted after every command |
| `STRING <text>` | type the text |
| `STRINGLN <text>` | type the text, then Enter |
| `ENTER` `TAB` `SPACE` `ESC` `DELETE` `BACKSPACE` `HOME` `END` | single keys |
| `UP` `DOWN` `LEFT` `RIGHT` | arrow keys |
| `F1`–`F12` | function keys |
| `GUI`/`WINDOWS` `CTRL` `ALT` `SHIFT` [+ key] | modifiers and combos |

Combos accept spaces or hyphens: `CTRL ALT DELETE` and `CTRL-ALT-DEL` both work.
`GUI r` opens the Windows Run dialog.
