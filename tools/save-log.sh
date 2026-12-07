#!/usr/bin/env bash
# Keeps the last run's log (the next launch overwrites it) and checks it.
#   tools/save-log.sh [name]
set -euo pipefail
cd "$(dirname "$0")/.."

KENSHI=${KENSHI:-$HOME/.local/share/Steam/steamapps/common/Kenshi}
mkdir -p testlogs
log=testlogs/$(date +%Y%m%d-%H%M%S)-${1:-run}.txt
cp "$KENSHI/RE_Kenshi_log.txt" "$log"
echo "saved $log"
grep "PON {" "$log" | tail -n +1 | cut -c1-400
