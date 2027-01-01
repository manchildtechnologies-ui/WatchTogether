#!/usr/bin/env bash
# The app test and the member/room tests, plain and under the thread checker, side by side.
cd "$(dirname "$0")/.."; h=$HOME/watch-together/host; r=$h/results; mkdir -p "$r" $h/shots $h/shots-tsan $h/shots-gate $h/d1 $h/d2 $h/d3 $h/loader
# The room helper as a PC program, and a stand-in for the PS5's loader to start it.
rm -rf "$h/assets"; cp -r assets "$h/assets"
clang-18 -std=gnu11 -O2 -Wall -Wextra -Werror helper/gateway.c -o "$h/assets/gateway.elf" || exit 1
python3 tests/test_loader.py "$h/loader" & loader=$!; trap 'kill $loader' EXIT
export WT_ASSETS=$h/assets WT_PICTURE=$PWD/tests/console-picture.png
one() { # name tag flags shots data [gate: refuse to listen and ignore O_NONBLOCK, as a PS5 does]
  [ -z "${6:-}" ] || export WT_NO_LISTEN=1 WT_BLOCKING=1
  if ! TAG=$2 SAN="$3" bash tests/build-host.sh app >"$r/$1.build" 2>&1; then
    echo "FAIL $1 did not build"; grep -A3 -E "error|undefined" "$r/$1.build" | head -20; return; fi
  WT_DATA=$h/$5/ TSAN_OPTIONS="exitcode=66 suppressions=$PWD/tests/tsan.supp" timeout 170 "$h/host_app$2" "$h/$4" ${7:-} >"$r/$1.log" 2>"$r/$1.err"
  echo "==== $1: exit $?"; grep -v "QR code\|^ok" "$r/$1.log"; grep -c ^ok "$r/$1.log"
  grep -A3 "WARNING: Thread" "$r/$1.err" | grep "#0" | sort | uniq -c | cut -c1-220; }
# Films from a shared folder and links: tests/file_servers.py passes on what is in $h/films.
python3 tests/file_servers.py "$h/films" 2>/dev/null & films=$!; trap 'kill $loader $films' EXIT
mkdir -p $h/shots-films $h/shots-films-tsan $h/d8 $h/d9; rm -f $h/d8/folders.json $h/d9/folders.json
one plain "" "" shots d1 & one gate -gate "" shots-gate d3 gate &
one threads -tsan -fsanitize=thread shots-tsan d2 gate &
one films "" "" shots-films d8 gate files &
one films-threads -tsan -fsanitize=thread shots-films-tsan d9 gate files &
(bash tests/build-host.sh room search heap >"$r/room.log" 2>&1; echo "==== room: exit $?"; tail -2 "$r/room.log") &
(node.exe tests/test_web_sync.mjs >"$r/web.log" 2>&1; echo "==== web page: exit $?"; grep -v "^ok" "$r/web.log") &
(sleep 1; python3 tests/test_gateway.py >"$r/gateway.log" 2>&1; echo "==== gateway: exit $?"; tail -12 "$r/gateway.log") &
for job in $(jobs -p); do [ "$job" = "$loader" ] || [ "$job" = "$films" ] || wait "$job"; done
