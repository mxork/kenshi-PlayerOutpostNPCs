#!/usr/bin/env bash
# Runs the in-game tests (src/Test.cpp) without anyone at the keyboard:
#   build, install (DLL + the reference save into the mod folder's test/),
#   write pon_test.ini (test mode on), launch Kenshi through Proton, wait for
#   the plugin's test_done line (it ends the game), keep the log, report.
# The trigger file is always removed afterwards, so the next normal launch is
# not in test mode. Standing permission (user, 2026-12-09) to write these
# into the installed mod folder.
# Usage: tools/test.sh [cases] [--no-build] [--window]
#   cases: comma list of case names (src/Test.cpp), default all
#   default: the game runs inside gamescope's headless backend (no window);
#   --window: a normal window instead (to watch; leave it alone)
#   IMPORT=1: start with Kenshi's Import of the save instead of a load; runs
#   the import case (and any cases named)
#   env REF=<ini> SAVES=<dir>: another save than test/testpon1.ini's
set -euo pipefail
cd "$(dirname "$0")/.."

CASES=all
BUILD=1
HEADLESS=1
for a in "$@"; do
    case $a in
        --no-build) BUILD=0 ;;
        --window) HEADLESS=0 ;;
        *) CASES=$a ;;
    esac
done

# REF: the test's ini (save name, fixtures); SAVES: the folder holding that
# save (copied into the mod folder each run, never written back)
REF=${REF:-test/testpon1.ini}
SAVES=${SAVES:-test/save}
STEAM=$HOME/.local/share/Steam
KENSHI=${KENSHI:-$STEAM/steamapps/common/Kenshi}
MODDIR=$KENSHI/mods/PlayerOutpostNPCs
PREFIX=$STEAM/steamapps/compatdata/233860
# the Proton the prefix was last run with (config_info line 1: "11.0-100")
PROTON_VERSION=$(head -1 "$PREFIX/config_info" | cut -d- -f1)
PROTON="$STEAM/steamapps/common/Proton $PROTON_VERSION/proton"
# Steam runs Proton inside the Steam Linux Runtime container its manifest
# names ("require_tool_appid"); we do the same.
RUNTIME_APPID=$(sed -n 's/.*"require_tool_appid" *"\([0-9]*\)".*/\1/p' "$(dirname "$PROTON")/toolmanifest.vdf")
RUNTIME_DIR=$(grep -l "\"appid\"[[:space:]]*\"$RUNTIME_APPID\"" "$STEAM"/steamapps/appmanifest_*.acf \
    | xargs sed -n 's/.*"installdir"[[:space:]]*"\(.*\)".*/\1/p')
ENTRY=$STEAM/steamapps/common/$RUNTIME_DIR/_v2-entry-point
LOG=$KENSHI/RE_Kenshi_log.txt
TIMEOUT=${TIMEOUT:-1200}

die() { echo "test: $*" >&2; exit 2; }

running=$(ps -eo comm,args | grep -i kenshi_x64 | grep -v grep || true)
[[ -z $running ]] || die "Kenshi is running; close it first"
[[ -x $PROTON ]] || die "no Proton at $PROTON"
[[ -x $ENTRY ]] || die "no Steam Linux Runtime entry point at $ENTRY"
command -v xdotool >/dev/null || die "xdotool needed (to press Play in the launcher)"
(( ! HEADLESS )) || command -v gamescope >/dev/null || die "gamescope needed (or --window)"
SAVE=$(sed -n 's/^save=//p' "$REF")
[[ -d $SAVES/$SAVE ]] || die "no reference save $SAVES/$SAVE"

if (( BUILD )); then
    ./build.sh
    python3 -I tools/check_imports.py build/PlayerOutpostNPCs.dll
fi
tools/install.sh

cleanup() { rm -f "$MODDIR/pon_test.ini"; }
trap cleanup EXIT

# a fresh copy of the reference save each run
rm -rf "$MODDIR/test"
mkdir -p "$MODDIR/test"
cp -a "$SAVES/$SAVE" "$MODDIR/test/"
{ cat "$REF"; echo "cases=$CASES"; echo "quit=1"; [[ -z ${IMPORT:-} ]] || echo "import=1"; } > "$MODDIR/pon_test.ini"
ls -la "$MODDIR/pon_test.ini" "$MODDIR/test/$SAVE" | head -3

start=$(date +%s)
echo "== launching Kenshi (cases: $CASES)"
# from the game folder, as Steam does: Ogre finds Plugins_x64.cfg (and its
# renderer) by relative path, else "No renderers available"
PROTON_LOG_FILE=$PWD/build/test-proton.log
PRESS=$PWD/tools/press_launcher.sh
GAME=("$ENTRY" --verb=waitforexitandrun -- "$PROTON" waitforexitandrun "$KENSHI/kenshi_x64.exe")
export STEAM_COMPAT_CLIENT_INSTALL_PATH=$STEAM STEAM_COMPAT_DATA_PATH=$PREFIX \
    SteamAppId=233860 SteamGameId=233860
if (( HEADLESS )); then
    # gamescope gives the game its own X display; the launcher press runs in
    # there with it
    (cd "$KENSHI" && exec gamescope --backend headless -w 1280 -h 720 -W 1280 -H 720 -- \
        bash -c '"$0" "$1" "$2" & exec "${@:3}"' "$PRESS" "$LOG" "$start" "${GAME[@]}") \
        > "$PROTON_LOG_FILE" 2>&1 &
    pid=$!
else
    (cd "$KENSHI" && exec "${GAME[@]}") > "$PROTON_LOG_FILE" 2>&1 &
    pid=$!
    "$PRESS" "$LOG" "$start" &
fi

# wait for test_done (or the game ending, or the timeout)
done_line=
while :; do
    if [[ -f $LOG ]] && (( $(stat -c %Y "$LOG") >= start )); then
        done_line=$(grep -a '"e":"test_done"' "$LOG" | tail -1 || true)
        [[ -n $done_line ]] && break
        fresh=1
        # test mode must be on within 90 s, else stop at once
        if (( $(date +%s) - start > 90 )) && ! grep -aq '"e":"test_mode"' "$LOG"; then
            echo "test: test mode not on after 90 s; ending the game"
            grep -a '"e":"test_probe"' "$LOG" | sed 's/^.*PON //' || true
            pkill -f 'kenshi_x64.exe' || true
            break
        fi
    fi
    if [[ -z ${fresh:-} ]] && (( $(date +%s) - start > 90 )); then
        echo "test: no new game log after 90 s (game did not start?); ending"
        pkill -f 'kenshi_x64.exe' || true
        break
    fi
    if ! kill -0 "$pid" 2>/dev/null; then
        echo "test: the game ended without test_done"
        break
    fi
    if (( $(date +%s) - start > TIMEOUT )); then
        echo "test: timeout after ${TIMEOUT}s; ending the game"
        pkill -f 'kenshi_x64.exe' || true
        break
    fi
    sleep 2
done
# the plugin ends the process itself; give Proton a moment to wind down
for _ in $(seq 1 15); do kill -0 "$pid" 2>/dev/null || break; sleep 1; done
pkill -f 'kenshi_x64.exe' 2>/dev/null || true

mkdir -p testlogs
kept=testlogs/$(date +%Y%m%d-%H%M%S)-autotest.txt
if [[ -z ${fresh:-} ]]; then
    echo "test: the game wrote no log this run (see build/test-proton.log)"
    exit 1
fi
cp "$LOG" "$kept"
echo "== log: $kept"
grep -a 'PON {"e":"test_' "$kept" | grep -aE '"test_(mode|load|load_set|loaded|case|done)"|"ok":false' \
    | sed 's/^.*PON //' | cut -c1-300 || true
[[ -n $done_line ]] || exit 1
grep -q '"failed":0' <<< "$done_line" && grep -q '"why":"all_cases"' <<< "$done_line"
