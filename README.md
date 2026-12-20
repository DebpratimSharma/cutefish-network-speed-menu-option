# Network Speed for Cutefish

A lightweight C meter with a native Cutefish C++ context menu.


<img width="240" height="40" alt="image" src="https://github.com/user-attachments/assets/769b6344-c903-4491-9baa-c7e4c776aef1" />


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

- **Autostart** switches startup at login on or off. A checkmark means on. A new installation starts with autostart enabled. Updates keep your choice.
- **Check for Updates** compares the installed Git revision with the latest commit on GitHub's `main` branch. A desktop notification shows the result. Run `./update` in the project directory to install an available update.
- **Quit** closes the meter without changing the autostart setting. Launch **Network Speed** again to bring it back.

Click outside the menu or press Escape to dismiss it. You can also use the arrow keys and Enter to choose an item.

Run the scripts as your normal user. You need Git, C and C++20 compilers, libc headers, `notify-send` and a recent Cutefish toolkit with embedded window support. On a minimal Cutefish installation, use `sudo apt install git gcc g++ libc6-dev fonts-inter libnotify-bin cutefish-toolkit`. If the Wayland or FreeType development files are missing, the installer downloads the packages with apt, extracts them in a temporary directory and removes them after building. For offline builds, have `libwayland-dev`, `libwayland-bin`, `wayland-protocols` and `libfreetype-dev` installed beforehand.

## Update or remove

Run these from the source directory.

| Command | Action |
| --- | --- |
| `./install` | Builds and tests this local copy, then installs it for your account. Preserves existing autostart preferences. |
| `./update` | Fetches the latest `main` from this GitHub repository into a temporary directory and runs its installer. Restarts a running meter. Leaves your local source files unchanged. |
| `./uninstall` | Removes the login entry, stops the meter and deletes its executable, helpers, launcher and icon. Keeps the source directory. |

Updates run code from this repository only when you request one. A failed download or build leaves the installed executable in place. To refresh your own checkout too, use `git pull --ff-only`.

The executable lives in `~/.local/bin/cutefish-network-speed`. The desktop entry and SVG icon live under `$XDG_DATA_HOME` (normally `~/.local/share`) in `applications` and `icons/hicolor/scalable/apps`.

When enabled, `$XDG_CONFIG_HOME/autostart/cutefish-network-speed.desktop` (normally `~/.config/autostart/cutefish-network-speed.desktop`) links to `$XDG_DATA_HOME/cutefish-network-speed/autostart.desktop`. Disabling autostart removes the link. The same data folder contains the native menu helper, update checker and installed Git revision. Uninstalling removes all of them.

## How it works

- Reads Linux byte counters from `/proc/net/dev` once per second and divides changes by actual elapsed time. New and reset counters start a fresh baseline.
- Sums hardware interfaces when available to avoid counting VPN and bridge traffic twice. Otherwise uses non-loopback interfaces. Counts local network traffic too.
- Draws into small, reusable Wayland shared-memory buffers only when the displayed values or bar settings change. The installer rasterizes the few required glyphs with FreeType. The meter links directly to libc and the Wayland client library.
- Opens the Cutefish toolkit's `ui::Menu` in a temporary helper. The toolkit handles layout, drawing, checkmarks, pointer selection and keyboard navigation. The helper exits when the menu closes.
- Keeps no traffic history. The meter contacts GitHub only when you choose **Check for Updates**. The check uses `git ls-remote` with a 15-second timeout and never downloads or executes an update. Install from a Git checkout or use `./update` to record a comparable revision.

For diagnostics, close the meter and run `~/.local/bin/cutefish-network-speed --verbose` from a terminal in Cutefish. It prints the menu bar slot size and readings. Press Ctrl+C to stop. You can also stop a running instance with `~/.local/bin/cutefish-network-speed --quit`.
