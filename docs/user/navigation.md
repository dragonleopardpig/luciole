# Navigation

Move between folders with the location bar, history, search and the keyboard.

## Edit the location

By default, the location bar shows clickable folder breadcrumbs. Double-click a breadcrumb or unused space, or press `Ctrl+L`, to edit the path. While you type a folder name, the rest of the first matching folder is filled in and selected: keep typing to narrow it, `Backspace` removes it, and `Tab`, `Right`, `End` or `Enter` accept it. `Escape` removes the suggestion; press it again to stop editing. `Tab` accepts a path completion when one is available.

Type or paste the path of a file and press `Enter` to open its folder with that file selected. This also works in the file picker.

Home and its descendants use Home as the breadcrumb root. You can still navigate above it.

Suggestions stay asynchronous while you type a network address. An unavailable or unmounted parent does not prevent you from finishing and submitting the address. Suggestions from remote folders keep their URI form, including escaped spaces and other filename bytes.

Enable **Settings → General → Always Show Full Path** to keep the current folder's absolute path or location URI visible. Click the field to edit it, or press `Ctrl+L` to select the whole address. Press `Enter` to open a location or `Escape` to restore the current address.

> [!TIP]
> When breadcrumbs are shown, enable **Settings → General → Single-Click Location Bar to Edit** to start editing with one click on the current breadcrumb or unused space.

## Search or filter a folder

By default, typing while browsing starts a recursive filename search rooted in the current folder. **Settings → General → When Typing** also offers **Filter Current Folder** and **Select Names**.

- **Search files…** looks in the current folder and its subfolders.
- **Filter files…** narrows the current listing by a case-insensitive name substring, without entering subfolders. `temp` matches `Template1.csv` and `Templates`, but not files inside `Templates`.
- **Select Names** makes typing select matching names. Explicit searches stay recursive.

In every view the text you typed is marked in each name, bold and in the accent colour, every time it occurs: `ot` marks both letters of `note1.txt`. A selected item keeps its own text colour with the match in bold. Case and accents are matched as the search matches them, so `STRASSE` marks `Straße`.

Click the field next to the location bar or press `Ctrl+F` to use the same scope. Clear the query or press `Escape` to return to the folder listing.

Two ticks at the end of the field choose what typing searches. Each lights up while it is on:

- **Subfolders** (stacked folders): on, typing searches this folder and all its subfolders; off, it looks in this folder only. The icon at the start of the field and a second `Ctrl+F` switch it too. It is the **When Typing** setting (**Search Subfolders** or **Filter Current Folder**), so the choice stays for every pane and window. With **Select Names**, the tick changes only the current pane.
- **File Contents** (page): on, a file is also found when its text contains what you type, in this folder or, with **Subfolders** on, its subfolders too. It is **Settings → General → Search File Contents**, off by default, and stays for every pane and window.

A content search reads text files the way name matching works, ignoring case and accents: `strasse` finds a file containing `Straße`. It skips binary files (a NUL byte in the first 8 KiB), links, special files and files over 64 MiB. Files on remote locations are read through their mount, which can be slow. There is no index: each search reads the files again, so a large folder tree takes a while, and results appear as they are found. Matching names are still marked bold; a file found by its text alone shows its name unmarked.

Under each result in a subfolder is the path to its folder, such as `alpha/beta`; results in the folder you searched from have nothing there. With **File Contents** on, a file whose text holds the query also shows the first line that matched, with the match bold, whether it was found by its text or its name: in List and Compact after the folder, as `alpha · line 1 of notes`; in Grid, where tiles are narrow, just the words around the match. A long line is cut near the match, and `…` marks where text was left out. Hover over the result for the whole line. A file whose name matches is listed even when its text does not; it then shows no line. With **File Contents** off, nothing is read and no lines show.

Hidden-file and backup-file visibility still apply.

Right-click a single search or filter result and choose **Show in Containing Folder** to leave the query, open its folder and select the item. This also works when the item is already in the current folder.

## Go back, forward or up

| Action | Shortcut |
| --- | --- |
| Back / Forward | `Alt+Left` / `Alt+Right` |
| Parent folder | `Alt+Up` or `Backspace` |
| Open selected item | `Enter` or `Alt+Down` |
| Home | `Alt+Home` |
| Edit location | `Ctrl+L` |
| Focus search | `Ctrl+F` |
| Refresh | `F5` |
| Show hidden files | `Ctrl+H` |
| Show all shortcuts | `F1` |

The mouse's Back and Forward side buttons work like the toolbar arrows. In split view, a side button over a pane uses that pane's history. Each button does nothing when its history is empty.

The **Parent Folder** toolbar button returns keyboard focus to the file view. After the parent loads, `F2` renames the folder you left and `Delete` moves it to Trash.

## Open a terminal here

Press `F4` to open or hide the embedded terminal in the active pane. Each split pane has its own shells. The terminal opens in the pane's current local folder, and reopening from another folder selects or starts a shell there, also when a symbolic link leads to the folder. A pane keeps up to 12 shells; at that limit the terminal shows them, so you can close one. Drag the terminal's top edge to resize it.

Closing a tab or window ends its shells; a reopened tab starts without them.

The folder background menu offers **Open Terminal Here**. A folder's own menu offers **Open in Terminal** for that folder. Turn off **Embedded Terminal** in Settings to open the configured external terminal. [Terminal selection](opening-files.md)

| Terminal action | Shortcut |
| --- | --- |
| New shell tab in the current shell's folder | `Ctrl+Shift+T` |
| Close the current shell tab | `Ctrl+Shift+W` |
| Switch shell tabs | `Ctrl+Page Up` / `Ctrl+Page Down` |
| Copy selected terminal text | `Ctrl+Shift+C` |
| Paste into the shell | `Ctrl+Shift+V` |
| Scroll back or forward by a page | `Shift+Page Up` / `Shift+Page Down` |

## Navigate with the keyboard

In List and Columns, `Right` or `Enter` enters the folder under the cursor. `Left` or `Backspace` goes to its parent. Entering selects the first item; going up selects the folder you left.

In a List folder tree, `Left` and `Right` collapse and expand folders first. Grid keeps them for moving between items. While typeahead or a search query is active, `Backspace` edits it.

The cursor ring marks the item the keyboard acts on and stays visible inside a multi-selection.

| Action | Shortcut |
| --- | --- |
| Move the cursor without changing the selection | `Ctrl+Arrow` |
| Select or unselect the item under the cursor | `Ctrl+Space` |
| Open folder in a new tab | `Ctrl+Enter` |
| Open folder in the other pane (splits if needed) | `Ctrl+Alt+Enter` |
| Open folder in a new window (a tab with **Single Window**) | `Shift+Enter` |
| Return focus to the file list | `Escape` |

`Ctrl+Shift+Enter` reverses the **Switch to New Folder Tabs** preference for that opening. The **Open In** submenu shows the current shortcuts. In the search field, `Down` or `Enter` moves to the results with the first one selected.

After you delete the selected item, selection moves to the next remaining item, or the previous one when there is none. See [keyboard shortcuts](keybinds.md) for every default and how to change it, and [undo and redo](undo-redo.md) for reverting changes.
