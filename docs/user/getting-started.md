# Getting started

Start Luciole, learn the window layout and pick up the shortcuts you will use most.

![The Luciole window: sidebar, location bar, file list and preview](assets/getting-started-window.webp)

## Start Luciole

```sh
luciole
luciole /path/to/folder
luciole 'file:///path/to/folder'
```

Without an argument, Luciole opens Home. Pass one directory path or URI to start elsewhere. A relative path names a folder under the directory where you ran the command. Remote addresses need the matching system backend; see [Network folders](network.md).

The first window opens at two thirds of the screen's width and three quarters of its height, and at least 1080 by 720 where the screen has room. Resize it, and the next window opens at the size the last one closed at. A window closed while maximized, full screen or tiled by the compositor leaves that size alone. The size is kept in `~/.local/state/luciole/state.toml`; delete its `window_width` and `window_height` lines to return to the default.

All windows share one Luciole process. Starting `luciole` while it runs opens a new window in that process, which costs far less memory than a separate instance. The process exits when its last window closes.

| Command | Effect |
|---|---|
| `luciole --help` | Show command syntax |
| `luciole --version` | Show the version and build revision |
| `luciole completions <shell>` | Print `bash`, `zsh` or `fish` completions |
| `luciole config validate <file>` | Check one TOML settings file without opening a window |

Bash, Zsh and Fish completions are installed with Luciole.

> [!NOTE]
> Installing Luciole does not make it the default file manager.

## Tour the window

From top to bottom:

- **Toolbar**: sidebar button (`F9`), back, forward and parent-folder arrows, view and sort controls, File Operations and the main menu.
- **Location bar**: breadcrumbs for the current folder. Click it or press `Ctrl+L` to type an address.
- **Sidebar**: Places, pinned folders and Drives.
- **File area**: the folder contents in Grid, List, Columns or Compact view.
- **Preview**: details of the selected file; toggle it with `F8`.
- **Status bar**: action messages, search and selection results. **Settings → Appearance → Always Show Status Bar** keeps it visible when idle.

## Learn the essential shortcuts

| Shortcut | Action |
|---|---|
| `Ctrl+L` | Edit the location |
| `Ctrl+F` | Search |
| `Alt+Left` | Back |
| `Alt+Up` | Go to the parent folder |
| `Ctrl+T` | New tab |
| `F3` | Split view |
| `Ctrl+1`, `Ctrl+2`, `Ctrl+3`, `Ctrl+4` | Grid, List, Columns or Compact view |
| `F8` | Toggle the preview |
| `Ctrl+,` | Open Settings |
| `F1` | Show all keyboard shortcuts |

The full list is in [Keyboard shortcuts](keybinds.md).

## Find your settings

Press `Ctrl+,` to open Settings inside the current window. Preferences save automatically. About is in the main menu. See [Settings](settings.md) and the [configuration reference](configuration.md).
