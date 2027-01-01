#!/usr/bin/env bash
# Builds and runs the PC tests in WSL. Usage: bash tests/build-host.sh [target...]
# Needs a static Linux build of FFmpeg in ~/watch-together/host/FFmpeg-png, PacBrew's headers
# (build.sh fetches them) and the source of libsmb2 6.1.0; WT_PACBREW and WT_LIBSMB2 say where.
# The PS5 build links the SMB library from PacBrew instead.
# TAG names a variant, SAN holds its extra compiler flags. Unchanged files are not compiled again.
set -euo pipefail
cd "$(dirname "$0")/.."
out=$HOME/watch-together/host; mkdir -p "$out"
ff=$out/FFmpeg-png # like the PS5's: with PNG pictures
[ ! -f tests/local.env ] || . tests/local.env
hb=${WT_PACBREW:-$PWD/.deps/pacbrew/v0.40.2/sysroot/user/homebrew} # after build.sh
smb=${WT_LIBSMB2:?set it to the source of libsmb2 6.1.0, here or in tests/local.env}
mkdir -p "$out/inc"; ln -sfn "$hb/include/curl" "$out/inc/curl"
TAG=${TAG:-}
flags="-std=c++20 -O2 -g -Wall -Wextra -Werror -fno-exceptions -fno-rtti -I$out/inc -I$ff -I$smb/include -DWT_SMB_FROM_SOURCE -DWT_NO_UPNP ${SAN:-}"
wrap="-Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc -Wl,--wrap=posix_memalign -Wl,--wrap=free"
curl="/usr/lib/x86_64-linux-gnu/libcurl.so.4 /lib/x86_64-linux-gnu/libz.so.1 $out/libsmb2.a -lpthread -lm"
av="$ff/libavformat/libavformat.a $ff/libavcodec/libavcodec.a $ff/libswscale/libswscale.a $ff/libswresample/libswresample.a $ff/libavutil/libavutil.a"
base="src/util.cpp src/media.cpp src/smb.cpp src/room.cpp src/room_code.cpp src/http.cpp src/room_server.cpp src/gateway.cpp src/room_client.cpp src/youtube.cpp src/youtube_net.cpp src/big_heap.cpp tests/platform_host.cpp"
video="src/player.cpp src/stream_source.cpp src/segment_source.cpp"
obj=$out/obj$TAG; mkdir -p "$obj"
exec 9>"$out/smb.lock"; flock 9
if [ ! -e "$out/libsmb2.a" ]; then
  mkdir -p "$out/smb"
  printf '%s\n' "$smb"/lib/*.c | xargs -P 6 -I{} sh -c 'clang-18 -O2 -g -w -DHAVE_CONFIG_H -D_GNU_SOURCE -I'"$smb"' -I'"$smb"'/include -I'"$smb"'/include/smb2 -I'"$smb"'/lib -c {} -o '"$out"'/smb/$(basename {}).o'
  ar rcs "$out/libsmb2.a" "$out"/smb/*.o
fi
exec 9>"$obj/lock"; flock 9 # two targets of one variant share these files
link() { # program source...
  local program=$1 todo=() objects=() s o newest; shift
  newest=$(ls -t src/*.hpp tests/build-host.sh | head -1)
  for s in "$@"; do
    o=$obj/$(basename "$s").o; objects+=("$o")
    if [ ! -e "$o" ] || [ "$s" -nt "$o" ] || [ "$newest" -nt "$o" ]; then todo+=("$s"); fi
  done
  [ ${#todo[@]} -eq 0 ] || printf '%s\n' "${todo[@]}" | xargs -P 6 -I{} sh -c "clang++-18 $flags -c {} -o $obj/\$(basename {}).o"
  clang++-18 ${SAN:-} $wrap "${objects[@]}" $av $curl -o "$out/$program"
}
for t in "${@:-room}"; do
  case $t in
    room) link "test_room$TAG" tests/test_room.cpp $base && "$out/test_room$TAG" ;;
    play) link test_play tests/test_play.cpp $video $base ;;
    pieces) link "test_pieces$TAG" tests/test_pieces.cpp $video $base ;;
    heap) link "test_heap$TAG" tests/test_heap.cpp $base && "$out/test_heap$TAG" ;;
    search) link test_search tests/test_search.cpp $base && "$out/test_search" ;;
    files) link "test_files$TAG" tests/test_files.cpp $video $base ;;
    server) link host_server tests/host_server.cpp $base ;;
    player) link test_player tests/test_player.cpp $video $base ;;
    intro) link "test_intro$TAG" tests/test_intro.cpp src/app.cpp src/app_draw.cpp src/gfx.cpp src/qr.cpp src/images.cpp src/portmap.cpp $video $base ;;
    app) link "host_app$TAG" tests/host_app.cpp src/app.cpp src/app_draw.cpp src/gfx.cpp src/qr.cpp src/images.cpp src/portmap.cpp $video $base ;;
  esac
done
