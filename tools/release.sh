#!/usr/bin/env bash
# Uploads a release to the Steam Workshop from the local mod/ folder, doing
# what the FCS upload did:
#   1. build; check the DLL's imports and that it carries PON_VERSION;
#   2. regenerate steam_description.txt from the README;
#   3. check mod/ holds exactly the release files (steamcmd uploads the whole
#      folder: anything else there, e.g. settings.ini, would go up too);
#   4. .mod header: description = Steam text, version and counter + 1
#      (tools/mod_header.py; reproduces the FCS's 0.5 .mod byte for byte);
#   5. .info: lastUpdate = now;
#   6. steamcmd workshop_build_item (content folder mod/, preview image,
#      title, visibility and tags from the .info, description, change note);
#   7. download the item into build/ and compare every file;
#   8. copy the release files into the installed mod folder (as install.sh,
#      plus the new .mod and .info);
#   9. commit the .mod and .info and tag v<version> (no push).
#
# Usage: STEAM_USER=<account> tools/release.sh "change note" [--dry-run]
#   --dry-run: steps 1-5 on copies in build/release/ (mod/ untouched), and
#   prints the VDF; nothing is uploaded, installed or committed.
# One-time setup: log in to steamcmd once in the isolated HOME (password,
# Steam Guard); afterwards the cached login is used:
#   HOME=$PWD/build/release/steamhome steamcmd +login <account> +quit
set -euo pipefail
cd "$(dirname "$0")/.."

NOTE=${1:-}
DRY=0
[[ ${2:-} == --dry-run || ${1:-} == --dry-run ]] && DRY=1
[[ $NOTE == --dry-run ]] && NOTE=${2:-}
if [[ -z $NOTE ]]; then
    echo 'usage: STEAM_USER=<account> tools/release.sh "change note" [--dry-run]' >&2
    exit 1
fi

APPID=233860
NAME=PlayerOutpostNPCs
KENSHI=${KENSHI:-$HOME/.local/share/Steam/steamapps/common/Kenshi}
INSTALLED=$KENSHI/mods/$NAME
WORK=$PWD/build/release
FILES=(LICENSE "$NAME.dll" "$NAME.mod" RE_Kenshi.json SOURCE.txt "_$NAME.img" "_$NAME.info")
VERSION=$(sed -n 's/^#define PON_VERSION "\(.*\)"/\1/p' src/Config.h)

die() { echo "release: $*" >&2; exit 1; }

# steamcmd runs only under its own HOME (build/release/steamhome). With the
# user's HOME, /usr/bin/steamcmd uses ~/.steam, whose root is the Steam
# client's folder: an anonymous session there (2026-12-09) reconfigured Kenshi
# to no depots and Steam deleted the whole install. Log in there once:
#   HOME=$PWD/build/release/steamhome steamcmd +login <account> +quit
STEAMHOME=$WORK/steamhome
isolated() {
    local root
    root=$(readlink -f "$STEAMHOME/.steam/root")
    [[ $root == "$STEAMHOME"/* ]] || die "steamcmd root $root is outside $STEAMHOME: refusing"
}
steamcmd_iso() { isolated; HOME=$STEAMHOME steamcmd "$@"; }

[[ -n $VERSION ]] || die "no PON_VERSION in src/Config.h"
if (( ! DRY )); then
    [[ -n ${STEAM_USER:-} ]] || die "set STEAM_USER to the Steam account that owns the item"
    [[ -z $(git status --porcelain) ]] || die "working tree not clean: commit first"
    ! git rev-parse -q --verify "refs/tags/v$VERSION" >/dev/null \
        || die "tag v$VERSION exists: bump PON_VERSION in src/Config.h"
    [[ -d $STEAMHOME/.steam ]] \
        || die "no isolated steamcmd login; run once: HOME=$STEAMHOME steamcmd +login $STEAM_USER +quit"
    isolated
fi
running=$(ps -eo comm,args | grep -i kenshi_x64 | grep -v grep || true)
[[ -z $running ]] || die "Kenshi is running; close it first"

echo "== 1. build $VERSION"
./build.sh
python3 -I tools/check_imports.py "build/$NAME.dll"
grep -qaF "$VERSION" "mod/$NAME.dll" || die "DLL does not carry version $VERSION"

echo "== 2. Steam text"
python3 -I tools/steam_description.py
(( $(wc -c < steam_description.txt) < 8000 )) || die "steam_description.txt over Steam's 8000 characters"

echo "== 3. mod/ contents"
extra=
for p in mod/* mod/.[!.]*; do
    [[ -e $p ]] || continue
    f=${p#mod/}
    [[ " ${FILES[*]} " == *" $f "* ]] || extra+=" $f"
done
[[ -z $extra ]] || die "mod/ holds files that are not released (move them out): $extra"
for f in "${FILES[@]}"; do [[ -f mod/$f ]] || die "mod/$f missing"; done

OUT=mod
if (( DRY )); then
    rm -rf "$WORK/dry" && mkdir -p "$WORK/dry"
    OUT=$WORK/dry
fi

echo "== 4. .mod header"
python3 -I tools/mod_header.py "mod/$NAME.mod" steam_description.txt "$OUT/$NAME.mod"

echo "== 5. .info"
python3 -I - "mod/_$NAME.info" "$OUT/_$NAME.info" <<'EOF'
import datetime, re, sys
src, out = sys.argv[1:3]
text = open(src, newline='').read()
now = datetime.datetime.now().astimezone().isoformat(timespec='microseconds')
now = now[:26] + '0' + now[26:]  # .NET writes 7 fraction digits
text, n = re.subn(r'<lastUpdate>[^<]*</lastUpdate>', '<lastUpdate>%s</lastUpdate>' % now, text)
assert n == 1, 'no lastUpdate in the .info'
open(out, 'w', newline='').write(text)
print(out + ': lastUpdate ' + now)
EOF

# item id, title and visibility from the .info (the FCS keeps them there)
read -r ITEM TITLE_VIS < <(python3 -I - "mod/_$NAME.info" <<'EOF'
import sys, xml.etree.ElementTree as ET
r = ET.parse(sys.argv[1]).getroot()
print(r.findtext('id'), r.findtext('visibility'), r.findtext('title'))
EOF
)
VISIBILITY=${TITLE_VIS%% *}
TITLE=${TITLE_VIS#* }
[[ $ITEM =~ ^[0-9]+$ ]] || die "no Workshop id in the .info"

echo "== 6. upload item $ITEM ($TITLE, visibility $VISIBILITY)"
mkdir -p "$WORK"
VDF=$WORK/workshop.vdf
python3 -I - "$VDF" "$APPID" "$ITEM" "$PWD/mod" "$PWD/mod/_$NAME.img" "$VISIBILITY" \
    "$TITLE" steam_description.txt "v$VERSION: $NOTE" <<'EOF'
import sys
out, appid, item, folder, preview, vis, title, desc, note = sys.argv[1:]
# steamcmd's KeyValues parser takes no escapes: a " ends the string (v0.6's
# first run failed to parse). Straight double quotes become curly ones.
def curly(s):
    out, open_ = [], True
    for c in s:
        if c == '"':
            out.append('\u201c' if open_ else '\u201d')
            open_ = not open_
        else:
            out.append(c)
    return ''.join(out)
def q(s):
    s = curly(s)
    assert '"' not in s
    return '"' + s + '"'
fields = [('appid', appid), ('publishedfileid', item), ('contentfolder', folder),
          ('previewfile', preview), ('visibility', vis), ('title', title),
          ('description', open(desc, encoding='utf-8').read().rstrip('\n')),
          ('changenote', note)]
with open(out, 'w', encoding='utf-8') as f:
    f.write('"workshopitem"\n{\n')
    for k, v in fields:
        f.write('\t%s\t%s\n' % (q(k), q(v)))
    f.write('}\n')
EOF
if (( DRY )); then
    echo "-- dry run: VDF (description cut):"
    sed 's/^\(\t"description"\t.\{60\}\).*/\1.../' "$VDF"
    echo "-- dry run done: results in $OUT; mod/ untouched, nothing uploaded"
    exit 0
fi
mkdir -p "$WORK/steamcmd"
log=$WORK/upload.log
steamcmd_iso +force_install_dir "$WORK/steamcmd" +login "$STEAM_USER" \
    +workshop_build_item "$VDF" +quit | tee "$log"
# (steamcmd on Linux prints harmless "Failed to init SDL ..." lines)
grep -q "Success" "$log" && ! grep -q "ERROR" "$log" \
    || die "upload failed (see $log); mod/ has the patched .mod and .info: git checkout mod/ to undo"

echo "== 7. verify"
rm -rf "$WORK/check"
steamcmd_iso +force_install_dir "$WORK/check" +login "$STEAM_USER" \
    +workshop_download_item "$APPID" "$ITEM" validate +quit | tail -2
GOT=$WORK/check/steamapps/workshop/content/$APPID/$ITEM
for f in "${FILES[@]}"; do cmp "mod/$f" "$GOT/$f" || die "Workshop copy of $f differs"; done
[[ $(ls -A "$GOT" | wc -l) == "${#FILES[@]}" ]] || die "Workshop copy has extra files: $(ls -A "$GOT")"
echo "Workshop item $ITEM matches mod/"

echo "== 8. install"
mkdir -p "$INSTALLED"
for f in "${FILES[@]}"; do cp "mod/$f" "$INSTALLED/"; done
echo "installed to $INSTALLED"

echo "== 9. commit and tag"
git add "mod/$NAME.mod" "mod/_$NAME.info"
git commit -q -m "Release v$VERSION: $NOTE"
git tag "v$VERSION"
echo "committed and tagged v$VERSION; push with: git push origin HEAD --tags"
