#!/usr/bin/env bash
# Presses real pointer buttons on Luciole in a private headless sway, as a user does: the preview's Markdown editor
# buttons, the formatted editor's toolbar, and Column view's side-column clicks. Run through `just pointer-test`,
# which provides sway and the pointer.
# Each case gets its own sway, private XDG folders and fake desktop apps that log the files they are given.
# The coordinates are for the 1600x1000 output below with the default layout.
set -euo pipefail
luciole=$(realpath "${1:?Pass the luciole executable}")
pointer=$(realpath "${2:?Pass the virtual-pointer executable}")
root=$(mktemp -d)
failures=0
sway_pid=
app_pid=

stop_case() {
  exec 3>&-
  [[ -n $app_pid ]] && kill "$app_pid" 2>/dev/null && wait "$app_pid" 2>/dev/null || true
  [[ -n $sway_pid ]] && kill "$sway_pid" 2>/dev/null && wait "$sway_pid" 2>/dev/null || true
  app_pid=
  sway_pid=
}
trap stop_case EXIT

desktop() {
  printf '[Desktop Entry]\nType=Application\nName=%s\nExec=%s %s %%F\nMimeType=text/markdown;text/plain;\n' \
    "$2" "$case/fake-app" "$1" > "$case/data/applications/$1.desktop"
}

# new_case <name> makes $case; put files in $case/docs, then start_case <config.toml text> opens ${open:-$case/docs}.
new_case() {
  case=$root/$1
  mkdir -p "$case"/{rt,config/luciole,data/applications,state,cache,xdg,docs}
  chmod 700 "$case/rt"
  printf '#!/bin/sh\nname=$1\nshift\nprintf "%%s\\n" "$@" >> "%s/$name.log"\n' "$case" > "$case/fake-app"
  chmod +x "$case/fake-app"
  desktop marktext MarkText
  desktop viewer Viewer
  printf '[Default Applications]\ntext/markdown=viewer.desktop;\ntext/plain=viewer.desktop;\n' \
    > "$case/config/mimeapps.list"
}

title() {
  swaymsg -t get_tree 2>/dev/null | python3 -c '
import json, sys
def walk(node):
    if node.get("pid") and node.get("name"):
        print(node["name"])
        return True
    return any(walk(child) for child in node.get("nodes", []) + node.get("floating_nodes", []))
walk(json.load(sys.stdin))' || true
}

start_case() {
  printf '%b' "$1" > "$case/config/luciole/config.toml"
  printf 'output HEADLESS-1 resolution 1600x1000 scale 1\ndefault_border none\n' > "$case/sway.conf"
  export XDG_RUNTIME_DIR=$case/rt XDG_CONFIG_HOME=$case/config XDG_DATA_HOME=$case/data XDG_STATE_HOME=$case/state
  export XDG_CACHE_HOME=$case/cache XDG_CONFIG_DIRS=$case/xdg
  # Local GIO only: gvfs daemons started on the session bus would reach for the real runtime folder.
  export GIO_USE_VFS=local GIO_USE_VOLUME_MONITOR=unix
  unset WAYLAND_DISPLAY DISPLAY SWAYSOCK
  WLR_BACKENDS=headless WLR_LIBINPUT_NO_DEVICES=1 WLR_RENDERER=pixman sway -c "$case/sway.conf" \
    > "$case/sway.log" 2>&1 &
  sway_pid=$!
  for _ in $(seq 100); do
    WAYLAND_DISPLAY=$(find "$case/rt" -maxdepth 1 -name 'wayland-[0-9]*' ! -name '*.lock' -printf '%f\n' | head -1)
    SWAYSOCK=$(find "$case/rt" -maxdepth 1 -name 'sway-ipc.*.sock' | head -1)
    [[ -n $WAYLAND_DISPLAY && -n $SWAYSOCK ]] && break
    sleep 0.1
  done
  export WAYLAND_DISPLAY SWAYSOCK
  # The pointer is plugged in before the app starts, so the app binds it at once.
  exec 3> >("$pointer" > "$case/pointer.log" 2>&1)
  sleep 0.5
  "$luciole" "${open:-$case/docs}" > "$case/luciole.log" 2>&1 &
  app_pid=$!
  for _ in $(seq 100); do
    [[ $(title) == *" - Luciole" ]] && break
    sleep 0.1
  done
  sleep 1.5
}

move() {
  echo "move $1 $2 1600 1000" >&3
  sleep 0.15
}
click() {
  move "$1" "$2"
  echo press >&3
  sleep 0.08
  echo release >&3
  sleep 0.15
}
double_click() {
  move "$1" "$2"
  echo press >&3
  sleep 0.05
  echo release >&3
  sleep 0.1
  echo press >&3
  sleep 0.05
  echo release >&3
  sleep 0.15
}
check() {
  if eval "$2"; then
    echo "ok: $1"
  else
    echo "FAIL: $1" >&2
    failures=$((failures + 1))
  fi
}

# The preview of a Markdown file offers its visual editor: the click opens the file there, not in the default app.
new_case markdown
printf '# Before\n\nFirst paragraph.\n' > "$case/docs/notes.md"
start_case '[browser]\nshow_preview = true\npreview_width = 460\nview_mode = "list"\n'
click 400 165
sleep 1
click 1528 120
sleep 1.5
check "Edit in MarkText opens the selected file in MarkText" \
  '[[ $(cat "$case/marktext.log" 2>/dev/null) == "$case/docs/notes.md" && ! -e "$case/viewer.log" ]]'
stop_case

# Edit formatted edits the Markdown as it reads, in the pane: a double click picks a word, Bold makes it bold and
# Save writes the Markdown. The pane's toolbar starts with Undo at x=1168; Bold is at x=1236 and Save at the foot.
new_case formatted
printf '# Before\n\nFirst paragraph.\n' > "$case/docs/notes.md"
start_case '[browser]\nshow_preview = true\npreview_width = 460\nview_mode = "list"\n'
click 400 165
sleep 1
click 1504 120
sleep 1.5
double_click 1180 308
click 1236 190
click 1558 969
sleep 1.5
check "Edit formatted: a double-clicked word, Bold, then Save writes it bold" \
  '[[ $(cat "$case/docs/notes.md") == "$(printf "# Before\n\n**First** paragraph.")" ]]'
stop_case

# Column view of docs/mid: the parent column lists mid, other.txt and top.txt, whose row is at y=184.
columns() {
  new_case "$1"
  mkdir -p "$case/docs/mid/sub"
  printf 'top\n' > "$case/docs/top.txt"
  printf 'other\n' > "$case/docs/other.txt"
  printf 'a\n' > "$case/docs/mid/a.txt"
  open=$case/docs/mid start_case '[browser]\nshow_preview = true\nview_mode = "miller"\n'
  check "Column view opens in mid" '[[ $(title) == "mid - Luciole" ]]'
}

columns columns-click
click 280 184
sleep 1.5
check "a click on a parent column's file brings that column into the middle" '[[ $(title) == "docs - Luciole" ]]'
stop_case

columns columns-double-click
double_click 280 184
sleep 1.5
check "a double-click on a parent column's file opens that file" \
  '[[ $(cat "$case/viewer.log" 2>/dev/null) == "$case/docs/top.txt" ]]'
stop_case

columns columns-jitter
move 280 184
echo press >&3
sleep 0.3
for x in 282 285 288; do move "$x" 186; done
sleep 0.3
echo release >&3
sleep 1.5
check "a shaky press on a parent column's file moves no file" \
  '[[ -e "$case/docs/top.txt" && $(find "$case" -name top.txt | wc -l) == 1 ]]'
check "a drag in a side column leaves the columns in place" '[[ $(title) == "mid - Luciole" ]]'
stop_case

if ((failures > 0)); then
  echo "$failures pointer check(s) failed; the cases' logs are in $root" >&2
  exit 1
fi
rm -rf "$root"
echo "All pointer checks passed"
