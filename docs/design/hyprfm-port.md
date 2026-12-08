# HyprFM feature parity

The comparison starts with [the personal HyprFM main branch at 063bda8](https://github.com/dragonleopardpig/hyprfm/tree/063bda8c0794ac58b08cad933a2a002b51b5270d) and [Luciole at 0a99727](https://github.com/noctalia-dev/luciole/tree/0a997279d287c1c33aa2dfdf5efc56a4ecb35a51). The HyprFM baseline has 63 commits beyond its upstream main. Their user-facing behavior is the parity target.

| Workflow | Luciole status | Parity check |
| --- | --- | --- |
| Independent split layouts and histories | Present in Luciole | Use the toolbar to set different layouts in the two panes. Verify navigation and selection in the other pane stay intact. |
| Filename filtering in every view and reveal from search | Present in Luciole | Set **When Typing → Filter Current Folder**. Filter in each view and reveal a result in its folder with the file selected. |
| File-view zoom | Implemented for both Ctrl+wheel and keyboard zoom. The status bar shows each pane's percentage. | Zoom each pane separately. Reset with Ctrl+0 and confirm the other pane's layout and zoom are unaffected. |
| Side preview width | Resizable up to the room available in the window. | Drag past 800 pixels, reopen the browser and check that the width returns. Check that both file panes remain visible in split view. |
| Compact view and input behavior | Pending | Compare horizontal scrolling, column widths, full names, keyboard selection, drag selection and density against HyprFM. Check Miller names, delegates and filename wrapping in the other views. |
| Sidebar navigation and device actions | Places, network locations, mounts and encrypted drive unlock are present. Pending checks cover FUSE mounts in Home, navigation that keeps the split, and Computer's drive overview, capacity bars and Properties. | Test side-by-side navigation and cancellable unlock. Confirm capacity colors at the 75% and 90% thresholds. |
| Split pane terminal | Pending | Run separate terminal sessions in both panes. Verify working directory on opening and reopening, shell focus, clipboard, mouse reporting, resize, scrollback and cleanup on closure. |
| Readable preview fallback | Implemented | Preview ASCII DXF and unfamiliar UTF-8 files in the native preview. Reject binary content and keep supported media decoders in use. |
| Preview navigation and zoom | Folder and file previews, document thumbnails and basic navigation are present. Pending work covers keyboard page changes, selectable text and independent preview zoom with reset. | Compare the quick preview and docked preview. Navigate images, PDF pages and text while keeping each preview's zoom. |
| Document formats and rendered source | Pending | Cover EPUB, MOBI, FB2, CBZ, XPS and DjVu with bounded previews. Check Markdown illustrations, math, front matter, footnotes and alerts, and HTML, SVG, CSV, TSV and JSON source switching. |
| Inline editing and pane scratchpads | Pending | Edit and save local source in quick and docked previews. Check external changes, unsaved edits, retained drafts, the original directory and pane focus. |
| Inline rename and creation | Inline rename is present. Inline new-file and new-folder naming are pending. | Check conflict and cancellation without changing existing files or losing selection. |
| Drag/drop, Trash and associations | Luciole has asynchronous file jobs, Trash restoration and Open With. Pending work covers automatic copy across mounts, Trash by extension, home Trash on separate filesystems, custom XDG Trash restoration and readback of default-app changes. | Use temporary filesystems and file fixtures. Check explicit modifiers, confirmed scope, cancellation, association errors and undo. |
| Theme catalog, icon pack and theme toggle | Noctalia supplies the current Automatic palette on the NixOS desktop. The Strata palette catalog, themed icons and toolbar toggle are pending. | Preserve asset licenses. Check representative light and dark themes, matching icons, text contrast and live theme changes. |
| Responsiveness and reliability | Review each workflow as it is ported. | Test slow mounts, navigation during background work, cancellation, rapid closure and stale worker results. Qt-specific fixes should translate into observable behavior or native regression tests. |

Keep the file chooser available while developing the standalone browser. Test any shared browser changes in both entry points.
