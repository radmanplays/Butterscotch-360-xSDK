#!/usr/bin/env sh
# Runs the packaged Xbox 360 port: under Xenia on Windows, or on a console over FTP.
#
#   ./run.sh xenia      run under Xenia Canary (Windows only; see the note below)
#   ./run.sh console    copy the .xex and data.win to a console over FTP
#   ./run.sh            same as "xenia"
#
# The package directory is the directory holding this script; data.win must sit beside the .xex.
#
# Xenia has no display controller, so the port's xsdk_present_open call fails with 0xC00000BB and the
# title ends there. Xenia is therefore only a start-up smoke check: it shows the .xex loads and
# reaches display init. The console is the real test (docs/TESTING.md).
#
# Environment:
#   XENIA        path to xenia_canary.exe (default: xenia_canary.exe on PATH)
#   XENIA_ARGS   extra Xenia arguments (replaces the defaults below)
#   CONSOLE      console address for FTP, e.g. 192.168.0.50
#   FTP_USER     FTP user name
#   FTP_PASS     FTP password
#   FTP_DIR      remote directory (default: Hdd1/xsdk/butterscotch)
set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
mode=${1:-xenia}

xex="$here/butterscotch.xex"
if [ ! -f "$xex" ]; then
    echo "run: $xex not found" >&2
    exit 1
fi
if [ ! -f "$here/data.win" ]; then
    echo "run: warning: no data.win beside the .xex; the title will not load a game" >&2
fi

case "$mode" in
    xenia)
        xenia=${XENIA:-xenia_canary.exe}
        # async_shader_compilation=false stops Xenia skipping draws while it compiles a shader.
        # readback_resolve=full lets the CPU see resolved pixels (harmless; the port reads none back).
        if [ -n "${XENIA_ARGS:-}" ]; then
            exec "$xenia" $XENIA_ARGS "$xex"
        else
            exec "$xenia" --readback_resolve=full --async_shader_compilation=false "$xex"
        fi
        ;;
    console)
        : "${CONSOLE:?set CONSOLE to the console address}"
        : "${FTP_USER:?set FTP_USER}"
        : "${FTP_PASS:?set FTP_PASS}"
        dir=${FTP_DIR:-Hdd1/xsdk/butterscotch}
        curl -T "$xex" --ftp-create-dirs "ftp://$CONSOLE/$dir/" --user "$FTP_USER:$FTP_PASS"
        # data.win plus every optional sidecar the title can load from beside the .xex:
        #   *.ogg               streamed audio (games that keep music outside data.win)
        #   credits.txt         text some games read at runtime
        #   *.mpg / *.mpeg      video files opened by video_open
        #   data.x360shaders    translated shader sidecar (only if the game has shaders)
        #   CONFIG.JSN          optional controller mapping override
        for f in "$here/data.win" "$here"/*.ogg "$here"/*.mpg "$here"/*.mpeg \
                 "$here/data.x360shaders" "$here/CONFIG.JSN" "$here/credits.txt"; do
            [ -f "$f" ] || continue
            curl -T "$f" "ftp://$CONSOLE/$dir/" --user "$FTP_USER:$FTP_PASS"
        done
        echo "run: launch $dir/butterscotch.xex from the console's dashboard"
        ;;
    *)
        echo "run: unknown mode '$mode' (use xenia or console)" >&2
        exit 1
        ;;
esac
