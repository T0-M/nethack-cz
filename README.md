<p align="center"><img src="docs/img/icon-128.png" width="96" alt="NetHack for CardputerZero icon"></p>

# NetHack for CardputerZero

A full-screen NetHack app for the M5Stack CardputerZero (320×170 screen, 46-key keyboard).

- **Play NetHack** runs a local game on the Cardputer, using the official Debian `nethack-console` package (`/usr/games/nethack`).
- **nethack.alt.org** connects to the public server over SSH (`nethack@alt.org`), or over telnet if `telnet` is installed. Telnet is unencrypted, so your nethack.alt.org password is sent in plain text. Use SSH unless you have a reason not to.

Both always get a real **80×24** terminal, the size NetHack and nethack.alt.org expect.

| View | Cell | Shows |
|---|---|---|
| Fit | 4×7 px | the whole 80×24 screen (320×168) |
| Medium | 5×8 px | 64×21, follows your cursor |
| Large | 6×10 px | 53×17, follows your cursor |
| Extra large | 8×13 px | 40×13, follows your cursor |

Press **Tab** to cycle through the views. In the zoomed views, the message line is word-wrapped at the top so the whole message is always visible, the two status lines stay pinned at the bottom, and the map scrolls to keep your `@` in view. Menus and text windows (inventory, item lists, `--More--` pages) are shown on their own in your current zoom font, with long lines word-wrapped to the screen. If a window is still too tall, its prompt stays at the bottom and **Fn+K / Fn+L** scroll the rest (a bar on the right shows where you are).

On the main menu, **F / X** (the keys printed with the up and down arrows) move the selection without holding Fn. Z and C work too.

## Screenshots

These are real frames from one game, captured at the device's 320×170 resolution and shown at 2× size.

| Menu | Fit (whole 80×24 screen) |
|---|---|
| <img src="docs/img/menu@2x.png" width="400" alt="Main menu"> | <img src="docs/img/fit@2x.png" width="400" alt="Fit view"> |
| **Medium** | **Large** |
| <img src="docs/img/medium@2x.png" width="400" alt="Medium zoom"> | <img src="docs/img/large@2x.png" width="400" alt="Large zoom"> |
| **Extra large** | **Inventory, Extra large** (long lines wrap) |
| <img src="docs/img/xl@2x.png" width="400" alt="Extra large zoom"> | <img src="docs/img/inventory@2x.png" width="400" alt="Inventory at Extra large zoom with wrapped lines"> |

## Keys

| Key | Does |
|---|---|
| Fn + F / Z / X / C | arrows ↑ ← ↓ →: walk (sent as `k h j l`, since NetHack's tty port ignores arrow escape codes) |
| Shift + arrow | run (`K H J L`) |
| `y u b n` | walk diagonally |
| Alt + arrow | real arrow keys (nethack.alt.org menus, its rc-file editor) |
| Fn + K / L / N / M | Page Up / Page Down / Home / End. In a zoomed menu that doesn't fit, Fn + K / L scroll it |
| Tab | zoom: Fit / Medium / Large / Extra large |
| Hold Esc (1.2 s) | pause menu: resume, zoom, end session |
| Ctrl + key | control characters, e.g. `Ctrl+X` |
| Alt + key | Meta (sent as an Esc prefix) |
| Sym + key | the symbols printed on the keys |

The Sym layer is read from `/usr/share/keymaps/tca8418_keypad_m5stack_keymap.map`, the same file the launcher uses. A built-in copy is used if that file is missing.

## Installing

Install NetHack from the CardputerZero App Store. The app uses Debian's own NetHack package, `nethack-console`, and the Store installs it automatically. If anything the app needs is missing, the Store installs the app with `apt-get`, which also fetches `nethack-console` and `openssh-client` (used for nethack.alt.org). The Cardputer needs to be online while it installs.

The NetHack version comes from your device's Debian release. The current CardputerZero image runs Debian 13 (trixie), so you get **NetHack 3.6.7**. Run `/usr/games/nethack --version` to check yours.

To install from a `.deb` yourself, use `sudo apt install ./nethack-cz_*.deb` rather than `dpkg -i`, so apt fetches the dependencies too.

## Local games

- Saves and high scores go in `/var/games/nethack`, which the Debian package manages.
- If that shared folder can't be used (its files are missing, or the system starts apps without the setgid permission NetHack relies on, which makes NetHack stop with "Is NetHack installed correctly?"), the app plays from a private folder instead: `~/.local/share/nethack-cz/playground`. Saves there stay separate from `/var/games/nethack`.
- If you have no `~/.nethackrc`, the app starts NetHack with `color,hilite_pet,lit_corridor,showexp,time,menucolors`. Create the file to use your own options.
- `DECgraphics` works. Line-drawing characters are drawn to the full cell, so walls join up.

## nethack.alt.org

You need Wi-Fi. The first connection accepts the server's SSH host key and saves it to `~/.ssh/known_hosts`. Register an account in the server's menu to keep your games and appear on the website.

## Build

On the device, or any arm64 Debian or Ubuntu machine:

```sh
sudo apt install build-essential dpkg-dev
make                 # -> build/nethack-cz
make deb             # -> build/nethack-cz_<version>_arm64.deb
sudo apt install ./build/nethack-cz_<version>_arm64.deb
```

The build has no library dependencies beyond libc. [libvterm](https://www.leonerd.org.uk/code/libvterm/) 0.3.3 is vendored in `third_party/` (MIT). The fonts in `src/fonts.h` come from the public-domain X11 misc-fixed fonts; regenerate them with `tools/gen_fonts.py`. To redraw the icon, run `tools/make_icon.py`.

### Testing without a device

`NHCZ_HEADLESS=1` skips the framebuffer and keyboard. `NHCZ_SCRIPT` drives the app and saves frames:

```sh
NHCZ_HEADLESS=1 NHCZ_SCRIPT="wait 300; key enter; wait 3000; type Bob\r; wait 2000; snap /tmp/a.ppm; quit" build/nethack-cz
```

Other environment variables:

- `NHCZ_FBDEV`: framebuffer device (default `/dev/fb0`)
- `NHCZ_INPUT`: use only this evdev device
- `--local` / `--nao`: skip the menu and start a game directly

## Publishing to the CardputerZero App Store

See [PUBLISHING.md](PUBLISHING.md).

## License

MIT for this app. NetHack is not bundled. It is installed from Debian under the NetHack General Public License.
