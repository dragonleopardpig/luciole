# Views and selection

Choose how a folder is shown, sorted and selected.

## Choose a view

Use the toolbar or main menu to pick a view.

![Grid view with thumbnails](assets/views-grid.webp)

| View | Shortcut | Shows |
| --- | --- | --- |
| Grid | `Ctrl+1` | Icons or thumbnails in tiles |
| List | `Ctrl+2` | One row per item with detail columns |
| Columns | `Ctrl+3` | Successive folder levels side by side |
| Compact | `Ctrl+4` | Small icons and filenames arranged down each column, then across |

![List view with detail columns](assets/views-list.webp)

Your choices become defaults for new pages; existing tabs and panes keep their own state. **Settings → Appearance → Reduce Animations** turns off fade-ins and other transitions.

Compact view scrolls sideways with the mouse wheel or a horizontal touchpad gesture. Use `Up` and `Down` to move between files and `Left` and `Right` to move between columns. **Settings → Views → Show Full Names in Compact View** widens the columns to fit long filenames. In split view, the layout button changes the active pane's layout.

## Zoom

`Ctrl`+wheel, `Ctrl+Plus` and `Ctrl+Minus` change the icon size in every view. `Ctrl+0` resets it. Each view keeps its own size. **Computer**, the drive overview, has no zoom, so these keys leave the file views' sizes unchanged there.

The status bar shows the zoom for its own pane. It appears when that pane is zoomed away from 100%.

Grid filenames wrap to two lines. Tiles grow vertically with the system font so filenames and enabled captions stay inside their selection and hover highlights.

## Browse in columns

Column view shows three columns, as HyprFM does: the parent folder on the left, the current folder in the middle and, on the right, what is selected there. A selected folder lists its contents; a selected file shows its preview, with the zoom, edit and Open buttons and the Details of the side preview. The scratchpad and the source editor open in the right column too. Column view needs no side preview, so **Show Preview** (`F8`) applies to the other views.

![Columns view showing three folder levels](assets/views-columns.webp)

Click an item in a side column to bring that column into the middle and select the item. The column moves once the click is over, so a double-click opens the item you pressed and a drag starts from where you pressed it. Clicking empty space leaves the current folder in place. Double-click a folder or press `Right` or `Enter` to open it. The same keys work for symbolic links to folders. Luciole keeps the link name in the path. `Left`, `Backspace` and `Alt+Up` go up from the current folder. The arrows work the same while you filter or search a column: type the first letters of a folder, press `Down` to move into the results and `Right` or `Enter` to open it. `Left` ends the filter, so the column shows its whole folder again, and goes up. To try it with **Settings → General → When Typing** set to **Filter Current Folder**, type `d` in a column with a Documents folder, press `Down` and `Right`: Documents opens in the middle column. Back and Forward retrace the folders you opened. **Settings → Views → Show Parent Folders** is on by default. Turn it off to leave the left column empty for the folder you entered Column view in.

The columns keep fixed shares of the pane: 20% for the parent, 50% for the current folder and the rest for the right column, whichever folder you are in. Drag a divider to change its own line only: the parent's line keeps the right column's width, and the current folder's line keeps the parent's. Every column keeps at least 12%. With a divider focused, `Left` and `Right` move it and `Home` restores the shares. The shares are saved and shared by all windows.

The location bar and tab title show the current folder in the middle column. A column's context menu applies to the item or folder under the pointer and keeps the current folder in place.

## Sort items

List headers sort by their column. Grid uses the toolbar's **Sort** menu, and the background right-click menu also offers **Sort**. In the menu, the chosen sort key and order are marked with a dotted circle and shown in bold, as is the chosen item of any menu of round choices such as **Group By**. Changing the order shows its start, and selected items stay selected.

Shown hidden items sort among visible ones by default. **Hidden Last**, in the **Sort** menu and Settings, puts them after the visible ones; **Folders First** then applies within each group.

**Size** orders folders by the size of everything inside them, in every view. Luciole counts it in the background on local drives while **Calculate Folder Sizes** is on, and a folder still being counted sorts after the others until its size is known. Network folders and links to folders are not counted. With the setting off, folders are ordered by name instead. **Items** orders folders by how many items they hold; files have no count and come after the folders in both directions.

## Group items

Choose **Group By → Type** or **Date Modified** from the main menu or the folder background menu. The toolbar's **Sort** menu offers the same choices. **None**, the default, turns grouping off. Grouping works in List and Grid; each group has a Tertiary-colored label and a neutral separator. Groups cannot be collapsed or selected as a whole.

Sorting still orders the files inside each group. Type groups use the same descriptions as the **Type** column, such as **PNG image** and **PDF document**. With **Folders First**, the folder group comes first; other type groups follow their labels alphabetically. Files awaiting their type appear under **Loading Metadata** and move when details arrive.

Date groups run from **Future**, **Today** and **Yesterday** through earlier this week, last week, earlier this month, last month and older files. Weeks begin on Monday, and days follow your local timezone. Missing dates appear last under **Unknown Date**. Date headings update across midnight while the folder stays open. Empty groups disappear when you filter.

Expanded list folders keep their children in the parent's group. Columns view and file pickers keep their ordinary layout. Grouping follows the same defaults and optional per-folder saving as sorting.

## Choose list columns

**Settings → List Columns** controls which columns show and their order. Extra columns include accessed and created time, owner, group, permissions, location and items. Missing metadata shows as unavailable.

Folders show their recursive size in the **Size** column, computed in the background for visible rows. The cell stays blank until the calculation finishes, and `≥` marks a partial result. Network folders stay blank. **Calculate Folder Sizes** in Settings turns this off. **Folder Size Limit**, below it, sets how many items are counted per folder, here and in the preview; larger folders show a partial size. **No Limit** always gives the exact size but costs more CPU on very large folders.

The **Items** column shows how many items each folder directly holds, counting what opening the folder would list: hidden and backup files count only while they are shown. Luciole reads only the names inside each folder, so counts are quick and fill in apart from sizes, whether or not **Calculate Folder Sizes** is on. Files, links to folders and network folders leave the cell blank.

> [!NOTE]
> In large folders, names can appear before details. **Reading…** means a value is still loading; **Unknown** means it could not be read.

Files show icons based on their names while details and thumbnails load, including video icons for recognized video filenames. Files without a recognized type show a generic file icon. The icon can change when Luciole reads the actual file type; theme artwork also loads asynchronously.

## Select items

Click an entry to select it, `Ctrl`+click to toggle it and `Shift`+click to select a range. Drag an area to select several.

| Action | Shortcut |
| --- | --- |
| Select all | `Ctrl+A` |
| Invert selection | `Ctrl+Shift+I` |
| Select by pattern | `Ctrl+S` |
| Clear selection | `Escape` |

In List and Column views, an entry is its whole row except a narrow strip at each side of the list or column. In grids, an entry is its whole tile except the tile's padding. An area drag can always start from those strips, from tile padding or below the last item.

Opening uses double-click by default. **Settings → General** offers single-click opening. Supported local archives open in the archive browser; see [archives](archives.md). **Open With** and default applications are in [opening files](opening-files.md).

## Remember a view per folder

Turn on **Settings → Views → Remember View and Sort per Folder** to save sorting, grouping and the Grid, List or Compact layout by folder. In split view, changing the layout affects the active pane. Opening a folder applies its remembered settings.

Folders you never changed follow the defaults. Choose **Use Default View for This Folder**, at the end of the **Sort** menu, to remove its own settings.

A renamed or moved folder starts from the defaults. While Columns is on, folders' own view choices do not apply. File picker windows ignore per-folder settings.

## Shorten long filenames

Overflowing names are shortened in the middle by default, keeping the beginning and ending visible. **Settings → Views → Long Filenames** also offers **Shorten at the End**, applied to open panes at once. Grid wraps names over two lines first.

## Format dates and times

File dates default to ISO 24-hour (`2026-12-03 19:34`). **Settings → Views → Date Format** also offers **Friendly** (`Today, 05:05`, `Yesterday, 19:34`, `Nov 10, 07:15`, `Aug 9, 2025`) and **Relative** (`5 minutes ago`, `Yesterday`, `3 weeks ago`) for List columns, Grid captions and archives, refreshing visible rows once a minute while open. **Settings → Views → Time Format** switches between **24-Hour** and **12-Hour** clocks everywhere timestamps appear; tooltips, Properties, Preview and transfer conflict dialogs keep exact dates so hovering or inspecting a file always shows the exact timestamp.

## Show custom folder icons

Luciole shows the icon set by a folder's `metadata::custom-icon-name` or `metadata::custom-icon` attribute (an image's `file://` URI), or by the `Icon=` key in its `.directory` file (a themed icon name or an absolute image path). Changes appear after the next listing, for example `F5`. Local NTFS volumes mounted with `ntfs-3g` support these custom icons too. Network filesystems keep plain icons.

Links show their target's icon with a link emblem.

Links at your configured XDG user-folder paths, such as Documents or Downloads, keep the corresponding special folder icon. Custom icons still take priority.

To choose an icon yourself, click **Change Icon…** in a local folder's Properties header. The choice is stored in the folder's `metadata::custom-icon-name` and its `.directory` file. Choose **Reset to Default** to restore the standard icon.

## Read the status bar

The status bar at the bottom of the file pane reports actions, search and selection. **Settings → Appearance → Always Show Status Bar** keeps it visible when idle, with the item count and free space when available.

For undo and redo of file changes, see [undo and redo](undo-redo.md).
