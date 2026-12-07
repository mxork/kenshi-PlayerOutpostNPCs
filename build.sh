#!/usr/bin/env bash
# Builds build/PlayerOutpostNPCs.dll with the VC++ 2010 x64 compiler under Wine.
# The toolchain lives outside the project; override with TOOLCHAIN=...
# The DLL and LICENSE are also copied into mod/, the folder to install and
# publish. TRACE=1 ./build.sh adds the investigation traces (see src/Config.h).
set -euo pipefail
cd "$(dirname "$0")"

NAME=PlayerOutpostNPCs
TOOLCHAIN=${TOOLCHAIN:-$HOME/.local/share/kenshi-toolchain}
export WINEPREFIX=$TOOLCHAIN/wineprefix WINEDEBUG=-all
unset DISPLAY WAYLAND_DISPLAY

VC="$TOOLCHAIN/msroot/vc_stdamd64/Program Files(64)/Microsoft Visual Studio 10.0/VC"
VCINC="$TOOLCHAIN/msroot/vc_stdx86/Program Files/Microsoft Visual Studio 10.0/VC/include"
SDK="$TOOLCHAIN/msroot/WinSDKBuild_amd64/Program Files/Microsoft SDKs/Windows/v7.1"
DEPS=$TOOLCHAIN/deps

win() { winepath -w "$1"; }
INCLUDE="$(win "$VCINC");$(win "$SDK/Include");$(win "$DEPS");$(win "$DEPS/KenshiLib/Include");$(win "$DEPS/KenshiLib/Include/kenshi");$(win "$DEPS/KenshiLib/Include/ogre");$(win "$DEPS/boost_1_60_0")"
LIB="$(win "$VC/lib/amd64");$(win "$SDK/Lib/x64");$(win "$DEPS/KenshiLib/Libraries");$(win "$DEPS/boost_1_60_0/stage/lib")"
export INCLUDE LIB

OUT=build
FLAGS=()
if [[ -n ${TRACE:-} ]]; then FLAGS+=("/DPON_TRACE=$TRACE"); fi

mkdir -p "$OUT" mod
rm -f "$OUT"/*.obj "$OUT/$NAME.dll"

# flags follow the Release configuration of KenshiLib_Examples
wine "$VC/bin/amd64/cl.exe" /nologo /c /W3 /O2 /Oi /Gy /GL /MD /EHsc \
    /DNDEBUG /D_CRT_SECURE_NO_WARNINGS /D_CONSOLE /DUNICODE /D_UNICODE \
    "${FLAGS[@]}" "/Fo${OUT//\//\\}\\" src\\*.cpp

wine "$VC/bin/amd64/link.exe" /nologo /DLL /LTCG /OPT:REF /OPT:ICF /MACHINE:X64 \
    "/OUT:${OUT//\//\\}\\$NAME.dll" "${OUT//\//\\}\\*.obj" \
    kenshilib.lib MyGUIEngine_x64.lib OgreMain_x64.lib user32.lib

cp "$OUT/$NAME.dll" LICENSE mod/

ls -l "$OUT/$NAME.dll"
