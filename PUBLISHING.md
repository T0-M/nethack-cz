# Publishing NetHack to the CardputerZero App Store

These steps follow M5Stack's [CardputerZero-AppBuilder](https://github.com/m5stack/CardputerZero-AppBuilder) docs (`README.md` and `docs/APP_BUILDER_JSON.md`) and the store's metadata policy (`.github/scripts/store_meta_policy.py` in [CardputerZero/packages](https://github.com/CardputerZero/packages)), as of November 2026.

## How the store works

- Every store app is a regular **arm64 `.deb`**. The store app installs it with apt.
- The launcher (APPLaunch) finds apps by their `.desktop` file in `/usr/share/APPLaunch/applications/`. Icons go in `/usr/share/APPLaunch/share/images/` (100×100 PNG).
- Apps must not run as root. The launcher starts them as the device's normal user. This package has no services, so that check passes.
- The listing comes from the `store` section of `app-builder.json`. You publish with M5Stack's `czdev` CLI. It uploads the `.deb` to a GitHub release on your fork of `CardputerZero/packages` and opens a PR with `meta.json`, the icon and the screenshots.
- Package names are first come, first served by GitHub login. Only the first publisher can push updates.
- **First release:** a maintainer merges it by hand after you post a short video of the app running on a real device in the PR comments. Later version bumps merge automatically once validation passes.

## What this repo already has

| Requirement | Where | Status |
|---|---|---|
| arm64 `.deb` with a `.desktop` file | `make deb` → `build/nethack-cz_<version>_arm64.deb` | done |
| No root services | none shipped | done |
| Real `Maintainer` (not a template value) | `packaging/build-deb.sh` (`MAINTAINER=` to override) | done, set to your GitHub noreply address |
| `store.summary` ≤ 80 chars | 60 chars | done |
| `store.categories` (1–2 from the enum) | `Games` | done |
| `store.screenshots`: 1–6 PNGs, 320×170, under `screenshots/` | 6 frames captured from one game | done |
| `store.icon`: square PNG, 128–512 px | `assets/icon-256.png` | done |
| `store.license` (SPDX) | `MIT` | done |
| `store.author.display_name` | `T0-M` | done (change it if you want your real name shown) |
| `store.share_code`: 4 chars, unique | `NHCZ` | free as of today |
| Store title unique | `NetHack` | free as of today |
| `store.permissions`: 7 booleans | `network: true` (for nethack.alt.org), all others false | done |
| `store.locales` (recommended) | zh-CN, ja | done |
| `store.source_repo` (recommended) | `https://github.com/T0-M/nethack-cz` | **repo doesn't exist yet** |

## Steps

1. **Create the GitHub repo** `T0-M/nethack-cz` and push this folder, or change `source_repo` and `Homepage` (in `packaging/build-deb.sh`) to wherever you host it.
2. **Test on the device.** Copy the `.deb` over and install it:
   ```sh
   scp build/nethack-cz_<version>_arm64.deb pi@<device-ip>:/tmp/
   ssh pi@<device-ip> "sudo apt install -y /tmp/nethack-cz_<version>_arm64.deb"
   ```
   `apt` pulls in `nethack-console` and `openssh-client`. NetHack then shows up in the launcher carousel. Check the keyboard (arrows, Sym symbols, Tab zoom, hold Esc), a local game with a save, and nethack.alt.org over Wi-Fi.
3. **Record a short video** of it running on the device. You'll need it for the first-release PR.
4. **Get `czdev`:**
   ```sh
   git clone https://github.com/CardputerZero/CardputerZero-AppBuilder.git
   ~/CardputerZero-AppBuilder/czdev login     # GitHub device-flow login, one time
   ```
5. **Publish** from this repo's root, where `app-builder.json` lives:
   ```sh
   ~/CardputerZero-AppBuilder/czdev publish --deb build/nethack-cz_<version>_arm64.deb
   ```
   This validates the `.deb` and runs the store's metadata policy locally. It uploads nothing if a check fails. If the checks pass, it prints the PR URL.
6. **Post the video** as a comment on that PR. A maintainer reviews it and merges. After that, the app is live in the store, and users can find it by searching or by typing share code `NHCZ`.

## Updating later

Bump `VERSION` (in the `Makefile`) and `version` (in `app-builder.json`). Then run `make deb` and `czdev publish --deb build/nethack-cz_<new>_arm64.deb`. `czdev bump` prints the next patch version. Updates merge automatically and replace the old version. To change only the listing, run `czdev publish --meta-only`.
