# Undo and redo

Step back through file operations with `Ctrl+Z`. Step forward again with `Ctrl+Shift+Z`.

## What can be undone

The main menu and the folder background menu name the next action, such as **Undo Create Folder**. Luciole keeps up to 50 reversible operations in memory, shared by all tabs and windows.

| Operation | Undo | Redo |
|---|---|---|
| Create folder, empty file, template document, link | Removes the unchanged new item (not to Trash) | Recreates it from the original content |
| Rename, batch rename | Restores the old names | Applies the new names |
| Copy | Deletes the unchanged copies; originals stay | Copies again from the source's current contents |
| Create Links | Deletes only the created links | Recreates links with the same targets, even if dangling |
| Move | Returns items to their original folders | Moves them back to the destination names |
| Move to Trash | Returns the items that reached Trash to their original folders | Moves them to Trash again |

A fully completed batch rename or move selection is one action. Text fields keep their own text undo.

## Mounted network folders

Copies from or to SFTP, SMB and WebDAV folders can be undone. So can moves inside one mounted SFTP server and account. Other remote moves, retries and partial jobs have no undo. See [network folders](network.md).

## When undo is refused

Undo checks everything before it changes anything. It is refused when:

- a created or copied item was changed, replaced or removed
- a new folder is no longer empty
- another item occupies a name the undo must restore (move it aside and retry)
- a copy's source is unavailable for redo (the problem is reported and you can retry)

If undoing a move to Trash stops partway, the restored items stay and Undo again restores the rest. Emptying Trash from another application, or changing an item there, ends its undo.

Later operations that Luciole recorded on the same item, and their Undo and Redo, do not count as changes. After you name a new folder inline (Create, then Rename) or copy files into it, Undo steps back through each operation and removes the folder last; Redo recreates the folder and repeats the later operations on it. A change from another application after Luciole's last operation on the item still refuses the entry, even a permission change that restores the old mode.

Merely reading a file does not count as a change. An undone folder merge removes only the items that were transferred; existing folders and other files stay.

> [!WARNING]
> **Replace** permanently discards the previous destination. Undo removes the new copy or moves your data back, but the replaced item stays gone.

## When history is cleared

- Starting another file job that changes files clears redo. Earlier Undo entries remain available while their recorded file identities and revisions still match.
- Removing a drive drops history entries that use that drive.
- Quitting Luciole clears it. It does not carry over between separate processes.
- Undo and redo are unavailable while a file job is running.
- Moves across file systems copy the data back, so they need free space and write access. Copy needs the source again for redo.

If a job completes with history too large to track, you get the result without an undo entry. Files that were already changed stay changed when an undo is interrupted. Check the report in [File Operations](file-operations.md#file-operations-popover).

Permanent deletion, restoring from Trash and external archive extraction have no undo. See [trash](trash.md).
