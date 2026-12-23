#!/usr/bin/env bash
# Presses real pointer buttons on Luciole in a private headless sway, as a user does: the preview's Markdown editor
# buttons, the formatted editor's toolbar, Column view's side-column clicks and video playback. Keys come from a virtual keyboard
# and text from an input method, composing first and then committed. Run through `just pointer-test`, which
# provides sway, the pointer and the keyboard with its input method.
# Each case gets its own sway, private XDG folders and fake desktop apps that log the files they are given.
# The coordinates are for the 1600x1000 output below with the default layout; at any other $scale it has as many more
# pixels and the same logical size.
set -euo pipefail
luciole=$(realpath "${1:?Pass the luciole executable}")
pointer=$(realpath "${2:?Pass the virtual-pointer executable}")
input=$(realpath "${3:?Pass the virtual-input executable}")
root=$(mktemp -d)
failures=0
sway_pid=
app_pid=

stop_case() {
  exec 3>&-
  exec 4>&-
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
# scale=1.25 start_case ... gives the display that scale.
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
  python3 -c 'import sys
scale = float(sys.argv[1])
print(f"output HEADLESS-1 resolution {round(1600 * scale)}x{round(1000 * scale)} scale {scale:g}\ndefault_border none")' \
    "${scale:-1}" > "$case/sway.conf"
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
  # The pointer and the keyboard are plugged in before the app starts, so the app binds them at once.
  exec 3> >("$pointer" > "$case/pointer.log" 2>&1)
  exec 4> >("$input" > "$case/input.log" 2>&1)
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
right_click() {
  move "$1" "$2"
  echo rpress >&3
  sleep 0.08
  echo rrelease >&3
  sleep 0.4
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
# send <command>: a key (`key ctrl+s`) or input method text (`preedit ni`, `commit 你`) for the focused field. The
# keyboard answers each command once the compositor has seen it; the next click must not overtake it.
send() {
  local before
  before=$(wc -l < "$case/input.log")
  echo "$1" >&4
  for _ in $(seq 50); do
    (($(wc -l < "$case/input.log") > before)) && break
    sleep 0.1
  done
  sleep 0.1
}
check() {
  if eval "$2"; then
    echo "ok: $1"
  else
    echo "FAIL: $1" >&2
    failures=$((failures + 1))
  fi
}

# The preview of a Markdown file offers the system's default Markdown editor, here the Viewer app that the case's
# mimeapps.list sets for text/markdown: the writing pen at (1528, 120) opens the selected file there.
new_case markdown
printf '# Before\n\nFirst paragraph.\n' > "$case/docs/notes.md"
start_case '[browser]\nshow_preview = true\npreview_width = 460\nview_mode = "list"\n'
click 400 165
sleep 1
click 1528 120
sleep 1.5
check "Edit in default Markdown editor opens the selected file in the system's default Markdown app" \
  '[[ $(cat "$case/viewer.log" 2>/dev/null) == "$case/docs/notes.md" && ! -e "$case/marktext.log" ]]'
stop_case

# markdown_editor picks another app for the same button: MarkText, not the default Viewer.
new_case markdown-chosen
printf '# Before\n\nFirst paragraph.\n' > "$case/docs/notes.md"
start_case '[browser]\nshow_preview = true\npreview_width = 460\nview_mode = "list"\nmarkdown_editor = "marktext.desktop"\n'
click 400 165
sleep 1
click 1528 120
sleep 1.5
check "Edit in MarkText, chosen in markdown_editor, opens the selected file in MarkText" \
  '[[ $(cat "$case/marktext.log" 2>/dev/null) == "$case/docs/notes.md" && ! -e "$case/viewer.log" ]]'
stop_case

# Edit formatted edits the Markdown as it reads, in the pane: a double click picks a word, Bold makes it bold and
# Save writes the Markdown. The pane's toolbar starts with Undo at x=1168 in three rows; Bold is at x=1236, Table
# at (1360, 226), the table's tools in the third row at y=262, the first paragraph at y=344 and Save at the foot.
new_case formatted
printf '# Before\n\nFirst paragraph.\n' > "$case/docs/notes.md"
start_case '[browser]\nshow_preview = true\npreview_width = 460\nview_mode = "list"\n'
click 400 165
sleep 1
click 1504 120
sleep 1.5
double_click 1180 344
click 1236 190
click 1558 969
sleep 1.5
check "Edit formatted: a double-clicked word, Bold, then Save writes it bold" \
  '[[ $(cat "$case/docs/notes.md") == "$(printf "# Before\n\n**First** paragraph.")" ]]'
stop_case

# A table made with the Table button, filled by typing and Tab, its Qty column aligned right with its button and
# its empty third column deleted with another; the input method composes the last cell. Ctrl+S saves.
new_case formatted-table
printf '# Before\n\nFirst paragraph.\n' > "$case/docs/notes.md"
start_case '[browser]\nshow_preview = true\npreview_width = 460\nview_mode = "list"\n'
click 400 165
sleep 1
click 1504 120
sleep 1.5
click 1450 344
click 1360 226
send "commit Name"
send "key Tab"
send "commit Qty"
send "key Tab"
send "key Tab"
send "commit Pears"
send "key Tab"
send "preedit shi er"
send "commit 十二"
click 1332 262
send "key Tab"
click 1200 262
send "key ctrl+s"
sleep 1.5
check "Edit formatted: Table, typing, Tab, Align right and Delete the column write a Markdown table" \
  '[[ $(cat "$case/docs/notes.md") == "$(printf "# Before\n\nFirst paragraph.\n\n| Name  |  Qty |\n| ----- | ---: |\n| Pears | 十二 |\n|       |      |")" ]]'
check "the input method's text reached the table" '! grep -q inactive "$case/input.log"'
stop_case

# A formula set apart is drawn stacked, its fraction bar at y=352 in the middle of the pane: a click on its right
# half puts the caret at its end and shows its TeX, Left steps into it, and the typed 0 goes into the denominator.
new_case formatted-math
printf '# Before\n\n$$\\frac{a+b+c}{2}$$\n\nLast.\n' > "$case/docs/notes.md"
start_case '[browser]\nshow_preview = true\npreview_width = 460\nview_mode = "list"\n'
click 400 165
sleep 1
click 1504 120
sleep 1.5
click 1385 352
send "key Left"
send "commit 0"
send "key ctrl+s"
sleep 1.5
check "Edit formatted: a click on a drawn fraction opens its TeX to edit" \
  '[[ $(cat "$case/docs/notes.md") == "$(printf "# Before\n\n\$\$\\\\frac{a+b+c}{20}\$\$\n\nLast.")" ]]'
stop_case

# A picture dragged from the file list, its row at y=207, onto the first paragraph's end goes in as an image named
# after its file; it is in the note's folder, so it is linked where it is. Ctrl+S saves.
new_case formatted-drop
printf '# Before\n\nFirst paragraph.\n' > "$case/docs/notes.md"
python3 - "$case/docs/zebra.png" <<'PNG'
import struct, sys, zlib
w, h = 80, 50
rows = b"".join(b"\x00" + bytes([200, 80, 40]) * w for _ in range(h))
def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
png += chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b"")
open(sys.argv[1], "wb").write(png)
PNG
start_case '[browser]\nshow_preview = true\npreview_width = 460\nview_mode = "list"\n'
click 400 165
sleep 1
click 1504 120
sleep 1.5
move 400 207
echo press >&3
sleep 0.1
for i in $(seq 1 20); do
  move $((400 + i * 45)) $((207 + i * 7))
done
sleep 0.3
echo release >&3
sleep 1.5
send "key ctrl+s"
sleep 1.5
check "Edit formatted: a picture dragged from the list onto the text goes in as an image" \
  '[[ $(cat "$case/docs/notes.md") == "$(printf "# Before\n\nFirst paragraph.![zebra](zebra.png)")" ]]'
stop_case

# Rows copied from a spreadsheet, cells split by tabs and one quoted with a tab inside, pasted with Ctrl+V at the
# end of the first paragraph become a table after it. wl-copy keeps them on the clipboard until it is stopped.
new_case formatted-paste
printf '# Before\n\nFirst paragraph.\n' > "$case/docs/notes.md"
start_case '[browser]\nshow_preview = true\npreview_width = 460\nview_mode = "list"\n'
click 400 165
sleep 1
click 1504 120
sleep 1.5
click 1450 344
printf 'Fruit\tQty\nPears\t12\nFigs\t"3\t4"\n' | wl-copy --foreground &
clip=$!
sleep 0.8
send "key ctrl+v"
sleep 0.5
send "key ctrl+s"
sleep 1.5
kill "$clip" 2>/dev/null || true
wait "$clip" 2>/dev/null || true
check "Edit formatted: spreadsheet rows pasted with Ctrl+V become a table" \
  '[[ $(cat "$case/docs/notes.md") == "$(printf "# Before\n\nFirst paragraph.\n\n| Fruit | Qty |\n| ----- | --- |\n| Pears | 12  |\n| Figs  | 3 4 |")" ]]'
stop_case

# The quick preview's own Edit formatted: the same editor in the popup, with Bold, typed text and Save there.
# Its menu item Preview is at (455, 268), the popup's Edit formatted at (932, 218), Bold at (456, 302), the first
# paragraph at y=424 and Save at (1198, 768).
new_case quick-formatted
printf '# Before\n\nFirst paragraph.\n' > "$case/docs/notes.md"
start_case '[browser]\nshow_preview = false\nview_mode = "list"\n'
right_click 400 165
sleep 0.4
click 455 268
sleep 1.5
click 932 218
sleep 1.5
double_click 397 424
click 456 302
click 700 424
send "commit  again"
send "preedit ni"
send "commit 你"
click 1198 768
sleep 1.5
check "quick preview Edit formatted: Bold, typed and composed text, then Save" \
  '[[ $(cat "$case/docs/notes.md") == "$(printf "# Before\n\n**First** paragraph. again你")" ]]'
stop_case

# Start on the middle video. Starting on the first would hide a jump back to the start of the playlist.
# Ctrl+C copies the highlighted file. The player's < and > keys take the same steps as uosc's buttons.
if command -v ffmpeg > /dev/null; then
  new_case columns-video
  # Ask the embedded player directly so a click that does nothing or toggles twice fails the check.
  mkdir -p "$case/config/mpv"
  printf 'input-ipc-server=%s/rt/mpv.sock\nscreenshot-dir=%s\n' "$case" "$case" > "$case/config/mpv/mpv.conf"
  player_property() {
    python3 - "$case/rt/mpv.sock" "$1" <<'PY'
import json, socket, sys
with socket.socket(socket.AF_UNIX) as player:
    player.settimeout(2)
    player.connect(sys.argv[1])
    player.sendall((json.dumps({"command": ["get_property", sys.argv[2]]}) + "\n").encode())
    for line in player.makefile():
        reply = json.loads(line)
        if "data" in reply and "event" not in reply:
            print(reply["data"])
            break
PY
  }
  mkdir -p "$case/docs/clips"
  for clip in a:red b:green c:blue; do
    ffmpeg -loglevel error -f lavfi -i "color=c=${clip#*:}:s=320x240:d=6:r=10" -c:v mpeg4 -pix_fmt yuv420p \
      "$case/docs/clips/${clip%%:*}.mp4"
  done
  # The middle video, played first, carries subtitles.
  printf '1\n00:00:00,000 --> 00:00:06,000\nHello\n' > "$case/words.srt"
  ffmpeg -loglevel error -i "$case/docs/clips/b.mp4" -i "$case/words.srt" -c:v copy -c:s mov_text "$case/b.mp4"
  mv "$case/b.mp4" "$case/docs/clips/b.mp4"
  printf 'between\n' > "$case/docs/clips/a2.txt"
  highlighted() {
    send "key ctrl+c"
    sleep 0.6
    timeout 3 wl-paste -t text/uri-list 2> /dev/null | tr -d '\r' | sed 's|.*/||'
  }
  open=$case/docs/clips start_case '[browser]\nview_mode = "miller"\n'
  send "key Down"
  send "key Down"
  send "key Down"
  sleep 1.5
  right_click 1388 428
  check "Column view: opening the still's menu does not start playback" '[[ ! -S $case/rt/mpv.sock ]]'
  send "key Escape"
  # Start away from the Play button at (1388, 428), then toggle on different parts of the picture.
  click 1270 398
  sleep 2.5
  check "Column view: clicking the still outside Play starts playback" '[[ $(player_property pause) == False ]]'
  pane_width=$(player_property osd-width)
  click 1490 468
  check "Column view: clicking the video pauses it" '[[ $(player_property pause) == True ]]'
  # The menu opens below the pointer. The speed submenu opens to its left.
  right_click 1270 365
  click 1360 592
  check "Video menu: turn off looping without resuming" \
    '[[ $(player_property loop-file) == False && $(player_property pause) == True ]]'
  right_click 1270 365
  click 1360 592
  check "Video menu: turn looping back on" '[[ $(player_property loop-file) == inf ]]'
  subtitles() { echo "$(player_property sid) $(player_property sub-visibility)"; }
  check "Video menu: the video starts with its subtitles" '[[ $(subtitles) == "1 True" ]]'
  right_click 1270 365
  click 1360 620
  check "Video menu: untick Subtitles without resuming" \
    '[[ $(subtitles) == "1 False" && $(player_property pause) == True ]]'
  right_click 1270 365
  click 1360 620
  check "Video menu: tick Subtitles again" '[[ $(subtitles) == "1 True" ]]'
  right_click 1270 365
  move 1480 651
  sleep 0.4
  click 1179 794
  check "Video menu: select 1.5x speed" '[[ $(player_property speed) == 1.5 ]]'
  right_click 1270 365
  click 1360 685
  sleep 0.5
  check "Video menu: save a screenshot of the paused frame" '[[ -s $case/mpv-shot0001.jpg ]]'
  click 1388 428
  check "Column view: clicking the paused video resumes it" '[[ $(player_property pause) == False ]]'
  check "Column view: Play stays on the selected middle video" '[[ $(highlighted) == b.mp4 ]]'
  send "key less"
  sleep 2
  check "Column view: Previous reaches the video before the starting one" '[[ $(highlighted) == a.mp4 ]]'
  send "key greater"
  sleep 2
  check "Column view: the player's Next highlights the next video, past a text file" '[[ $(highlighted) == b.mp4 ]]'
  send "key greater"
  sleep 2
  check "Column view: the player plays on, and Next again highlights the video after" '[[ $(highlighted) == c.mp4 ]]'
  send "key less"
  sleep 2
  check "Column view: the player's Previous highlights the video before" '[[ $(highlighted) == b.mp4 ]]'
  right_click 1270 365
  click 1360 412
  sleep 0.5
  right_click 1388 428
  click 1410 474
  sleep 1.5
  check "Video menu: Stop returns to the still, where Play Muted starts the video" \
    '[[ $(player_property mute) == True && $(player_property pause) == False ]]'
  stop_case

  # On a scaled display the player must draw every pixel of its place, not a smaller picture that is then stretched,
  # and take the pointer and its controls' sizes in those pixels.
  new_case scaled-video
  mkdir -p "$case/config/mpv/script-opts"
  printf 'input-ipc-server=%s/rt/mpv.sock\n' "$case" > "$case/config/mpv/mpv.conf"
  printf 'scale=2\n' > "$case/config/mpv/script-opts/uosc.conf"
  cp -r "$root/columns-video/docs/clips" "$case/docs/clips"
  open=$case/docs/clips scale=1.25 start_case '[browser]\nview_mode = "miller"\n'
  send "key Down"
  sleep 1.5
  click 1270 398
  sleep 2.5
  # The width only: the text under the video takes a little less or more height at another scale.
  check "Scaled display: the video has all the pixels of its pane" \
    '(((extra = $(player_property osd-width) - pane_width * 5 / 4) >= 0 && extra <= 1))'
  check "Scaled display: the player's controls grow from the user's own size" \
    '[[ $(player_property script-opts) == *"'"'uosc-scale': '2.5'"'"* ]]'
  send "key F11"
  sleep 1.5
  move 800 500
  check "Scaled display: full screen draws every pixel" \
    '[[ $(player_property osd-width)x$(player_property osd-height) == 2000x1250 ]]'
  check "Scaled display: the player sees the pointer where it is" \
    '[[ $(player_property mouse-pos) == "{'"'x': 1000, 'y': 625, 'hover': True}"'" ]]'
  swaymsg output HEADLESS-1 scale 2 > /dev/null
  sleep 1.5
  move 400 500
  check "Scaled display: a new scale keeps every pixel, the pointer and the controls right" \
    '[[ $(player_property osd-width)x$(player_property osd-height) == 2000x1250 &&
      $(player_property mouse-pos) == "{'"'x': 500, 'y': 625, 'hover': True}"'" &&
      $(player_property script-opts) == *"'"'uosc-scale': '4'"'"* ]]'
  stop_case
else
  echo "skipped: Column view video steps need ffmpeg to make the clips"
fi

# A folder symlink has no child column until opened. Both keys should enter it by its link name and select the
# first child so a second Right can keep going.
for key in Right Return; do
  new_case "columns-link-$key"
  mkdir -p "$case/target/inside"
  ln -s ../target "$case/docs/alias"
  start_case '[browser]\nview_mode = "miller"\n'
  send "key Home"
  send "key $key"
  sleep 0.8
  check "Column view: $key opens a folder symlink" '[[ $(title) == "alias - Luciole" ]]'
  send "key Right"
  sleep 0.8
  check "Column view: Right after $key enters the first child" '[[ $(title) == "inside - Luciole" ]]'
  stop_case
done

# Right only navigates. Enter can still open a link to a document in its viewer.
new_case columns-file-link
printf 'text\n' > "$case/note.txt"
ln -s ../note.txt "$case/docs/note.txt"
start_case '[browser]\nview_mode = "miller"\n'
send "key Home"
send "key Right"
sleep 0.8
check "Column view: Right leaves a file link alone" '[[ $(title) == "docs - Luciole" && ! -e $case/viewer.log ]]'
send "key Return"
sleep 1
check "Column view: Enter opens a file link in its viewer" '[[ $(cat "$case/viewer.log" 2>/dev/null) == "$case/docs/note.txt" ]]'
stop_case

# Column view with typing set to filter: keys typed in a column filter it, Down moves into the results, and the
# arrows still move between folders. Right opens the folder picked from the results, as Enter does; Left leaves the
# filtered column for its parent, and the column left behind lists its whole folder again, so a new filter finds
# cherry there.
new_case columns-filter
mkdir -p "$case/docs/top/apple" "$case/docs/top/banana" "$case/docs/top/berry" "$case/docs/top/cherry"
ln -s apple "$case/docs/top/link"
printf 'inside\n' > "$case/docs/top/banana/inside.txt"
open=$case/docs/top start_case '[browser]\nshow_preview = false\nview_mode = "miller"\ntyping_mode = "filter"\n'
send "key b"
send "key Down"
send "key Right"
sleep 0.8
check "Column view: Right opens a folder picked from a filter" '[[ $(title) == "banana - Luciole" ]]'
send "key Left"
sleep 0.8
send "key b"
send "key Down"
send "key Left"
sleep 0.8
check "Column view: Left leaves a filtered column for its parent" '[[ $(title) == "docs - Luciole" ]]'
send "key Right"
sleep 0.8
send "key c"
send "key Down"
send "key Return"
sleep 0.8
check "Column view: the column left by Left is no longer filtered" '[[ $(title) == "cherry - Luciole" ]]'
send "key Left"
sleep 0.8
send "key k"
send "key Down"
send "key Right"
sleep 0.8
check "Column view: Right opens a filtered folder symlink" '[[ $(title) == "link - Luciole" ]]'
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
