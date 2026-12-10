#pragma once

#include <sys/stat.h>

// Revisions that Luciole's own history operations left behind, shared by every receipt in the process.
//
// A receipt records an item's revision when its operation completes. With several entries in Undo and Redo, later
// entries can rename the same item, add and remove entries in the same folder, and be undone again. Each of those
// changes the item's change time, and a folder's modification time, link count and size, without changing what the
// earlier receipt protects. The operations note the revisions they leave here, so the earlier receipt can tell them
// apart from outside changes. Anything that changed an item after the last noted revision still refuses it. A Redo
// that recreates a removed item gives it a new identity; receipts recorded for the old one may follow it.
namespace luciole::history {
  // `revision` is what an own history operation just left. Call right after the operation.
  void noteRevision(const struct stat& revision);
  // Notes the current revision of `fd`; an fstat() failure leaves nothing noted.
  void noteRevisionOf(int fd);
  // An own Undo verified the item at `verified` and removed it.
  void noteRemoved(const struct stat& verified);
  // An own Redo recreated the removed `original` as `created`.
  void noteRecreated(const struct stat& original, const struct stat& created);
  // True when `actual` is `recorded`, or when nothing changed the item since an own history operation left it as
  // `actual` and it differs from `recorded` only where those operations change items: the change time, and for a
  // folder its entry bookkeeping (modification time, link count and size). Content, type, mode and ownership must
  // match. A folder's entries are not compared; callers that need them check the entries themselves.
  bool sameRevision(const struct stat& recorded, const struct stat& actual);
  // True when `current` is an own Redo's recreation of the removed item that `recorded` describes, unchanged since,
  // with the same type, mode and ownership (and size for a file). `recorded` must match the revision the Undo
  // verified before it removed the item, as sameRevision() would accept it.
  bool recreated(const struct stat& recorded, const struct stat& current);
} // namespace luciole::history
