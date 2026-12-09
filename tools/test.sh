#!/usr/bin/env bash
# Runs the in-game tests (src/Test.cpp) without anyone at the keyboard:
#   build, install (DLL + the reference save into the mod folder's test/),
#   write pon_test.ini (test mode on), launch Kenshi through Proton, wait for
#   the plugin's test_done line (it ends the game), keep the log, report.
# The trigger file is always removed afterwards, so the next normal launch is
# not in test mode. Standing permission (user, 2026-12-09) to write these
# into the installed mod folder.
# Usage: tools/test.sh [cases] [--no-build]
#   cases: comma list of case names (src/Test.cpp), default all
set -euo pipefail
cd "$(dirname "$0")/.."

CASES=all
BUILD=1
for a in "$@"; do
    case $a in
        --no-build) BUILD=0 ;;
        *) CASES=$a ;;
    esac
done

REF=test/testpon1.ini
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
SAVE=$(sed -n 's/^save=//p' "$REF")
[[ -d test/save/$SAVE ]] || die "no reference save test/save/$SAVE"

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
cp -a "test/save/$SAVE" "$MODDIR/test/"
{ cat "$REF"; echo "cases=$CASES"; echo "quit=1"; } > "$MODDIR/pon_test.ini"
ls -la "$MODDIR/pon_test.ini" "$MODDIR/test/$SAVE" | head -3

start=$(date +%s)
echo "== launching Kenshi (cases: $CASES)"
# from the game folder, as Steam does: Ogre finds Plugins_x64.cfg (and its
# renderer) by relative path, else "No renderers available"
PROTON_LOG_FILE=$PWD/build/test-proton.log
(cd "$KENSHI" && STEAM_COMPAT_CLIENT_INSTALL_PATH=$STEAM STEAM_COMPAT_DATA_PATH=$PREFIX \
    SteamAppId=233860 SteamGameId=233860 \
    exec "$ENTRY" --verb=waitforexitandrun -- \
    "$PROTON" waitforexitandrun "$KENSHI/kenshi_x64.exe") > "$PROTON_LOG_FILE" 2>&1 &
pid=$!

# wait for test_done (or the game ending, or the timeout)
done_line=
while :; do
    if [[ -f $LOG ]] && (( $(stat -c %Y "$LOG") >= start )); then
        # the game's launcher dialog (GameLauncher, a modal shown by
        # Renderer::setupConfig, no switch to skip it): press its default
        # button (Play) until RE_Kenshi reports the mods loading after it
        if ! grep -aq "Load mod hook" "$LOG" && (( $(date +%s) - ${pressed:-0} >= 5 )); then
            win=$(xdotool search --name '^Kenshi [0-9.]+ - x64' 2>/dev/null | tail -1 || true)
            if [[ -n $win ]]; then
                pressed=$(date +%s)
                echo "test: pressing Play in the launcher (window $win)"
                xdotool windowactivate --sync "$win" key --clearmodifiers Return 2>/dev/null || true
            fi
        fi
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
