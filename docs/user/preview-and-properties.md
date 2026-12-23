# Preview and Properties

See what a file contains and inspect its details without opening it.

## Use the side preview

The side preview is on by default. `F8` toggles it, as does **Show Preview** in the ⋮ menu and **Settings → Appearance → Show Preview**. Column view has no side preview: its right column previews the selected file instead. Drag its divider to give the preview as much room as the window allows. The preview keeps a minimum width of 208 logical pixels and leaves room for each file pane. The preferred width is saved and returns when the window has room for it again.

![The side preview of an image with its details](assets/preview-side.webp)

The preview fills the height of the pane above the file's name and Details. When the Details are taller than the pane, the preview keeps a smaller box and the pane scrolls.

The side pane and Quick Preview share a toolbar at the top. Use the open folder icon for **Open** or the arrow leaving a square for **Open With**. Hover over any icon to see its action.

It shows essential facts such as size, dimensions, format and duration when available. Selecting a folder shows its calculated size and how many files and folders it holds. Large folders may take a moment or report a partial result.

## Open a quick preview

Select one item and press `Space`. Press `Space` or `Escape` to close it.

In Quick Preview, `Left` and `Right` step one item. When the preview has no scrollable text or document pages, `Up` and `Down` step through the files using the current layout.

When a text preview is long enough to scroll, `Up`, `Down`, `Page Up`, `Page Down`, `Home` and `End` scroll its contents. Click the text first to use these keys in the side preview.

Use the zoom buttons or hold `Ctrl` while scrolling over text, an image or a document page. `Ctrl+Plus` and `Ctrl+Minus` also adjust the zoom. Click the percentage to reset it to 100%. Each pane keeps separate text and image zoom levels for the side preview and Quick Preview. Drag an enlarged image or document page to see the area outside the preview.

For text files, use **Expand text preview** in the header to give the text more room. Use the same button to collapse it.

Images, video stills or embedded video covers, document pages and embedded audio artwork depend on available decoders and helpers. Video previews show a still image. See [optional features](installation.md#optional-features).

## Play a video

With video playback built in, click anywhere on a local video's still in the side preview or Column view's right column to start playback. Click the picture again to pause or resume, including in fullscreen. The picture and its controls are drawn at the display's full resolution, including on a scaled display such as 4K at 125%.

Right-click the still to choose **Play**, **Play Muted** or **Play Fullscreen**. During playback, right-click the picture to jump back or forward five seconds, mute audio, loop the video, turn subtitles on or off, change playback speed or take a screenshot. **Stop** returns to the still. Selecting another file also stops playback.

**Subtitles** has a tick while subtitles are on, and is greyed out when the video has none. Turning them on shows the track you last watched, otherwise the video's default track.

**Playback Speed** offers 0.25× to 2× in steps of 0.25×. **Take Screenshot** saves the video frame to the desktop unless your mpv settings specify another folder. During playback, `Shift`+right-click runs your configured mpv right-click action.

Use **Next Video** and **Previous Video** or mpv's `>` and `<` keys to move between videos in the order shown in the folder. The player skips other files and highlights the video it starts playing.

## Turn document pages

Multi-page PDFs, e-books, comics and scans show a page counter and arrows. Scroll over the page or use `Up`, `Down`, `Page Up` and `Page Down` to turn pages. `Home` and `End` jump to the first and last page. Click the page first to use these keys in the side preview. The side preview and Quick Preview keep their own page positions while you view the same file.

Local previews cover PDF, EPUB, MOBI, PRC, AZW, AZW3, FB2, FB2.ZIP, CBZ, CBT, XPS, OpenXPS and DjVu. Luciole gives reflowable books a fixed page layout so resizing or zooming keeps your place. MuPDF and DjVuLibre run inside Bubblewrap for their document formats. Encrypted books that require a password or DRM unlock may be unavailable.

## Use custom thumbnailers

Luciole reads the same `.thumbnailer` entries as GNOME Files. Put a user entry in `$XDG_DATA_HOME/thumbnailers` (normally `~/.local/share/thumbnailers`) or install a system entry in a `thumbnailers` directory on `$XDG_DATA_DIRS`. Register the file's MIME type with your system and restart Luciole after adding or changing an entry.

Luciole reuses valid shared thumbnails first, then tries its built-in providers and any matching installed helper. Installed helpers need Bubblewrap and must write a PNG. Inside the sandbox they can read the source file and runtime files and write to a private output directory. If you change the command and want to regenerate a thumbnail Luciole already made, use **Settings → Thumbnails → Clear Cache**.

## Preview text and desktop entries

When Luciole shortens a text preview, click the document icon (**View Full Text**) in the toolbar to read the file as plain text. For large files, use the arrows beside the page number to move between pages. Double arrows jump to the first or last page. Scroll within each page or press `End` to reach its last line. Click the curved arrow (**Back to Preview**) to restore the original excerpt or rendered view.

Readable local UTF-8 text formats, including YAML and desktop-entry contents, have text previews. With `bat` on `PATH`, recognized languages use the active Luciole palette in both previews. Desktop entries also show their localized application or link name and description in the preview and in Properties.

Luciole also checks unfamiliar local formats for readable UTF-8 text when it cannot render a thumbnail. This lets you inspect ASCII DXF drawings and text files with unrecognized extensions.

Markdown, HTML, SVG, CSV, TSV and JSON have rendered previews in the side pane and Quick Preview. Use the **Show Source** button beside the zoom controls to see the original text, then select **Show Rendered Preview** to return. CSV and TSV open as tables with horizontal scrolling, and JSON opens with indentation.

Markdown supports GitHub-style tables, task lists, alerts, footnotes, front matter and mathematical notation. The preview sets a Markdown file out as **Edit formatted** does: headings bold and large, each bullet, number or task box beside the first line of its item's text, nested lists one step further in, and quotes beside a bar. To try it, select a `.md` file with a numbered list whose items hold bullets, such as `1. **Manual Design**:` followed by indented `- Craft masks` lines: the number stands on the line of **Manual Design**, and the bullets are indented below it. Luciole lays out HTML as an offline document with native typography. It displays permitted local illustrations and self-contained SVG diagrams. The rendered view uses Luciole's theme, with scripts, remote resources and page CSS omitted.

Drag over text to select it in either preview. Press `Ctrl+A` with the text focused to select the whole excerpt or current text page and `Ctrl+C` to copy the selection.

## Edit a text file or write a note

The pencil with angle brackets (**Edit source**) in the preview header opens a local text file for editing. Save with `Ctrl+S` or **Save**. If the file changed on disk after you opened it, the editor reports the conflict and keeps your draft. The editor supports regular files up to 1 MiB on disk and preserves the original encoding and line-ending style for supported text files; a file that mixes line endings keeps each line's own. While a save runs, the editor takes no typing, so nothing typed then is lost.

A Markdown file also has **Edit formatted**, the letter A in the preview header. It edits the document in the pane as it reads: headings large, bold text bold, lists with their bullets and numbers, task lists with boxes to tick, quotes, code and rules. You never type Markdown. Select text and press a button in the toolbar above the text, and Luciole writes the Markdown for you. Its toolbar holds Undo and Redo, then Bold, Italic, Strikethrough, Code, Formula, Link and Image, then Heading 1 to 3 and Paragraph, then Bulleted list, Numbered list, Task list, Quote, Code block, Horizontal rule and Table, then Outdent and Indent, and last the table's own buttons. A lit button shows the style or block where the caret is; the table's buttons work only with the caret in a table and stay grey elsewhere.

To try it, select a `.md` file with the preview shown and click the A. Double-click a word and press **B**: the word turns bold. Press **Save** or `Ctrl+S`; the file now has `**word**`, and the preview shows it bold. The rest of the file is written back exactly as it was. Click a task's box to tick it. For a link, select the words, press the chain (or `Ctrl+K`), type the address and press Enter; the broken chain in that row removes a link.

The keyboard works as in a word processor. `Ctrl+B`, `Ctrl+I` and `Ctrl+E` toggle bold, italic and code, `Ctrl+Shift+X` strikethrough, `Ctrl+1` to `Ctrl+6` make headings and `Ctrl+0` a paragraph. Enter starts a new paragraph or list item, Shift+Enter breaks the line, Tab and Shift+Tab indent and outdent list items, and `Ctrl+Z` and `Ctrl+Y` undo and redo. `Ctrl+C` copies the selection as Markdown, so pasting it back keeps its styles. `Esc` closes the editor and asks before it drops unsaved changes. HTML and front matter show as their Markdown source on a grey band, and typing there edits that source as text.

Tables show as tables, with a grid and a bold header row. Press **Table** to put a table of three columns and three rows where the caret is; the caret goes into its first cell. Type in a cell as anywhere else. Tab moves to the next cell, and in the last cell it adds a row; Shift+Tab moves back. Enter moves down a row, and in the last row it leaves the table for a new line after it. With the caret in a cell, **Insert a row above**, **Insert a row below**, **Insert a column left** and **Insert a column right** add rows and columns, **Delete the row** and **Delete the column** remove them, and **Delete the table** removes the whole table. **Align the column left**, **Center the column** and **Align the column right** align the column the caret is in; press the lit one again to drop the alignment. To try it, click at the end of a paragraph, press **Table**, type `Name`, press Tab, type `Qty`, press Tab twice, type `Pears`, press Tab, type `12`, press **Align the column right** and save. The file has a Markdown table with the Qty column aligned right. Rows copied from a spreadsheet paste as a table with `Ctrl+V`: in text, a new table goes where the caret is, its first row the header; in a table, the cells fill from the caret's cell on, and the table grows rows and columns to hold them. Only rows with the same number of cells, two or more, make a table; other text pastes as it is. To try it, copy two rows of two cells in a spreadsheet, click at the end of a paragraph, press `Ctrl+V` and save: the file has a table of those cells.

Formulas are written in LaTeX between dollar signs, and the editor draws them as maths. Short ones stay on one line: `$x^2 + y_1$` shows as x² + y₁. Fractions, roots, binomials, matrices, cases, lines over and under, and tall delimiters are set out stacked, as in print: `$\frac{a}{b}$` shows a over a bar over b, `$\sqrt{x+1}$` a root sign with its bar over x + 1, and `$\begin{pmatrix} 1 & 2 \\ 3 & 4 \end{pmatrix}$` a matrix between tall brackets. A formula between double dollar signs on its own line stands in the middle, bigger, and a sum or limit there has its limits over and under it: `$$\sum_{i=1}^{n} i = \frac{n(n+1)}{2}$$`. Click a formula, or move the caret into it, to see and edit its LaTeX; it is drawn as maths again once the caret leaves it. For a new formula, select the text and press **Formula** or `Ctrl+M`, or press `Ctrl+M`, type the LaTeX and press `Ctrl+M` again. Typing at the end of a formula goes after it, not into it. To try it, type `E = mc^2`, select it, press `Ctrl+M` and save: the file has `$E = mc^2$`, and the editor shows E = mc². Then type `\frac{1}{2}`, select it and press `Ctrl+M`: the editor shows 1 over 2, and a click on it shows the LaTeX again.

Images show as a chip with their description, and below it the picture itself when it is a file next to the note or in a folder under it. Press **Image** to add one at the caret, or with the caret on an image to change it: type the picture's address, such as `pics/cat.png`, and a short description, then press Enter or **Apply**. **Remove image** deletes the image, and `Esc` closes the row unchanged. Pictures outside the note's folder and web addresses keep their address in the file but show no picture. To add pictures, you can also drag picture files from the file list, or from another app, onto the text: they go in where you drop them, each described by its file's name. A picture in the note's folder or a folder under it is linked where it is; one from elsewhere is copied into an `images` folder beside the note first, so the note shows it wherever the picture came from. To try it, drag a `.png` from the file list onto the end of a paragraph and save: the file has `![name](name.png)` there.

Quick Preview of a Markdown file has the same **Edit formatted** button in its header: it opens the editor in the popup, with the same toolbar, and **Save** writes the file. To try it, right-click a `.md` file, choose **Preview**, press the A, double-click a word, press **B** and **Save**.

A Markdown file also has **Edit in default Markdown editor**, the writing pen beside **Edit source**. It opens the file in the app your desktop opens Markdown files with, in that app's own window; its tooltip names the app, as in **Edit in default Markdown editor (MarkText)**. A visual editor such as MarkText or Typora edits the rendered document directly, with no Markdown syntax to type. Each time you save there, the preview updates to the saved file. To try it, select a `.md` file with the preview shown, click the writing pen, change a heading in the editor and save. The preview shows the new heading.

The default Markdown app is the one your desktop opens Markdown files with: the default set for them, else an app installed for them. Change it in your desktop's default applications, for example with `xdg-mime default marktext.desktop text/markdown`, and the button follows. The `markdown_editor` setting, under **Settings → Appearance → Preview → Markdown Editor**, can choose another app for this button only. Empty, shown as **System default**, uses the default app. A desktop file such as `typora.desktop` uses that app, and the button reads **Edit in Typora**. The value `none` hides the button. If no app is found, Markdown files show only **Edit source**. The file picker offers neither editor.

The **Scratchpad** button in the toolbar or Quick Preview opens a note for the active pane. Edit the suggested filename and save with `Ctrl+S`. Luciole creates a new file in the folder where the note started. Hide the scratchpad and open it again to continue the draft. Luciole asks before closing a pane, tab or window that contains unsaved edits.

## Check file types

Luciole uses the system MIME database, and inspects content when the name is not enough. A text `.bash_history` can show as **Plain text document** with MIME `text/plain`; an unrecognized binary stays a generic file. The list, preview and Properties show the same type.

## Open Properties

Press `Alt+Return`, or hold `Alt` while clicking an item (single-click with single-click opening, double-click with double-click opening). `Alt`-click works in List, Grid and Columns; `Alt`-drag still offers the transfer action menu.

Properties shows the facts the system can read. Images can include pixel dimensions, videos codecs and duration, and PDFs page information. A mounted drive's Properties shows its file system type and live free space. The dialog stays open when you switch windows; close it with its buttons or `Escape`.

## Count a folder's contents

For a folder, Properties starts a separate recursive count and size calculation. Its **Stop** button cancels it, and detailed notes appear when parts could not be read.

Totals stay inside the starting filesystem: a folder mounted inside the tree counts as one folder and is not entered unless you selected it too. Totals are unavailable for network locations and Trash.

## Inspect a symbolic link

For a symbolic link, Properties and the side preview show **Link Target** as stored in the link and **Resolved Target** as the final absolute path. A missing, inaccessible or looping target shows **Target Status** instead.

The other facts and permission controls describe the link itself, and a folder link's target contents are not counted. Opening a valid link follows its target. An unavailable target reports an error and keeps the current folder open.

## Change permissions and ownership

Properties edits permissions and ownership on local files. With several items selected, changes apply to all of them. Recursive changes are explicit: selecting a folder never changes its contents by itself.

Enable **Include Folder Contents**, choose separate file and folder changes, then click **Apply** to start a recursive job. **Details…** shows the per-item results in the same-sized dialog, with a scrolling list above the summary and buttons. **Back** returns to the editor; **Copy Report** copies the results.

**Advanced Permissions** opens the POSIX ACL editor on supported local filesystems. Luciole reports changes the system refuses or does not support instead of claiming success.

> [!NOTE]
> Recursive permission changes skip mounted network shares inside the folder.

## Change a folder's icon

Local folders have a **Change Icon…** button in the Properties header. See [custom folder icons](views.md#show-custom-folder-icons).
