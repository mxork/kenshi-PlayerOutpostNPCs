#!/usr/bin/env bash
# Installs the built mod/ folder as the local mod "PlayerOutpostNPCs".
set -euo pipefail
cd "$(dirname "$0")/.."

KENSHI=${KENSHI:-$HOME/.local/share/Steam/steamapps/common/Kenshi}
if [[ ! -f mod/PlayerOutpostNPCs.dll ]]; then
    echo "nothing built; run ./build.sh first" >&2
    exit 1
fi
if pgrep -x 'Kenshi_x64.exe|kenshi_x64.exe' > /dev/null; then
    echo "Kenshi is running; close it first." >&2
    exit 1
fi
target=$KENSHI/mods/PlayerOutpostNPCs
mkdir -p "$target"
cp mod/PlayerOutpostNPCs.dll mod/RE_Kenshi.json mod/LICENSE mod/SOURCE.txt "$target/"
cp mod/_PlayerOutpostNPCs.img "$target/" # the Workshop preview image
# keep a .mod that may have been edited in the FCS
[[ -f $target/PlayerOutpostNPCs.mod ]] || cp mod/PlayerOutpostNPCs.mod "$target/"
echo "installed to $target"
