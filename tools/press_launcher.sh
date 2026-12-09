#!/usr/bin/env bash
# Presses Play in Kenshi's launcher: the game always opens it (GameLauncher,
# a modal shown by Renderer::setupConfig, with no switch to skip it). Finds
# the window by its title on $DISPLAY and presses Return (the default button,
# Play) every 5 s until RE_Kenshi logs "Load mod hook" (written after the
# launcher closes), so no keys reach the game itself. Gives up after 5 min.
# Run by tools/test.sh: outside for a windowed run, inside gamescope (its own
# X display) for a headless one.
# Usage: press_launcher.sh RE_KENSHI_LOG START_EPOCH
LOG=$1
START=$2
while (( $(date +%s) - START < 300 )); do
    if [[ -f $LOG ]] && (( $(stat -c %Y "$LOG") >= START )) && grep -aq "Load mod hook" "$LOG"; then
        exit 0
    fi
    win=$(xdotool search --name '^Kenshi [0-9.]+ - x64' 2>/dev/null | tail -1)
    if [[ -n $win ]]; then
        echo "test: pressing Play in the launcher (window $win, display $DISPLAY)"
        # windowactivate needs a window manager with _NET_ACTIVE_WINDOW;
        # windowfocus (XSetInputFocus) does not
        timeout 5 xdotool windowactivate --sync "$win" 2>/dev/null \
            || timeout 5 xdotool windowfocus --sync "$win" 2>/dev/null || true
        xdotool key --clearmodifiers Return 2>/dev/null || true
        sleep 5
    else
        sleep 1
    fi
done
echo "test: launcher not passed after 300 s"
exit 1
