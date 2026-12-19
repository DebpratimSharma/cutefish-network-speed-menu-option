# Network Speed for Cutefish

A small C app that shows two live rates directly in the Cutefish menu bar.

```text
↓ 15.3 MB/s   ↑ 23.3 KB/s
```

Download is on the left and upload is on the right, with a fixed 12-pixel gap. Each switches independently between decimal KB/s and MB/s (1 KB = 1,000 bytes). The meter follows the menu bar's foreground colour.

## Install

Use a recent **Cutefish Wayland** session with the [native status item protocol](https://github.com/cutefishos/cutefish-compositor/blob/3444bcd71b04595049ebfe941c315a16e738a5a9/protocols/cutefish-status-item-v1.xml). Older X11 releases and desktops with only a system tray are unsupported.

```sh
git clone --depth 1 https://github.com/DebpratimSharma/cutefish-network-speed-menu-option.git
cd cutefish-network-speed-menu-option
./install
```

Choose **Network Speed** in the application menu to show or hide the meter. Right-click either speed to open its menu.

- **Autostart** switches startup at login on or off. The blue switch means on. A new installation starts with autostart enabled. Updates keep your choice.
- **Quit** closes the meter without changing the autostart setting. Launch **Network Speed** again to bring it back.

Click outside the menu or press Escape to dismiss it. You can also use the arrow keys and Enter to choose an item.

Run the scripts as your normal user. You need Git, a C compiler, libc headers and the standard Cutefish runtime libraries and fonts. On a minimal Debian-based system, install the prerequisites with `sudo apt install git gcc libc6-dev fonts-inter`. If the Wayland or FreeType development files are missing, the installer downloads the packages with apt, extracts them in a temporary directory and removes them after building. For offline builds, have `libwayland-dev`, `libwayland-bin`, `wayland-protocols` and `libfreetype-dev` installed beforehand.

## Update or remove

Run these from the source directory.

| Command | Action |
| --- | --- |
| `./install` | Builds and tests this local copy, then installs it for your account. Preserves existing autostart preferences. |
| `./update` | Fetches the latest `main` from this GitHub repository into a temporary directory and runs its installer. Restarts a running meter. Leaves your local source files unchanged. |
| `./uninstall` | Removes the login entry, stops the meter and deletes its executable, launcher and icon. Keeps the source directory. |

Updates run code from this repository only when you request one. A failed download or build leaves the installed executable in place. To refresh your own checkout too, use `git pull --ff-only`.

The executable lives in `~/.local/bin/cutefish-network-speed`. The desktop entry and SVG icon live under `$XDG_DATA_HOME` (normally `~/.local/share`) in `applications` and `icons/hicolor/scalable/apps`.

When enabled, `$XDG_CONFIG_HOME/autostart/cutefish-network-speed.desktop` (normally `~/.config/autostart/cutefish-network-speed.desktop`) links to `$XDG_DATA_HOME/cutefish-network-speed/autostart.desktop`. Disabling autostart removes the link. Uninstalling removes both files.

## How it works

- Reads Linux byte counters from `/proc/net/dev` once per second and divides changes by actual elapsed time. New and reset counters start a fresh baseline.
- Sums hardware interfaces when available to avoid counting VPN and bridge traffic twice. Otherwise uses non-loopback interfaces. Counts local network traffic too.
- Draws into small, reusable Wayland shared-memory buffers only when the displayed values or bar settings change. The installer rasterizes the few required glyphs with FreeType. The meter links directly to libc and the Wayland client library.
- Keeps no traffic history, runs no background updater and makes no internet requests while monitoring.

For diagnostics, close the meter and run `~/.local/bin/cutefish-network-speed --verbose` from a terminal in Cutefish. It prints the menu bar slot size and readings. Press Ctrl+C to stop. You can also stop a running instance with `~/.local/bin/cutefish-network-speed --quit`.
