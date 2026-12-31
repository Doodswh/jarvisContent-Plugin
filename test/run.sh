#!/bin/bash
# Builds the plugin and checks it with a stand-in for the game:   bash test/run.sh <path of MarvelHeroesOmega.exe>
cd "$(dirname "$0")/.."; cmd //c '.\build.bat test' || exit 1
bad=0
for c in content nothing version changed; do
    t="build/try/$c Игра é"; rm -rf "$t"; w="$t"/UnrealEngine3/Binaries/Win64; p="$t"/UnrealEngine3/MarvelGame/CookedPCConsole; mkdir -p "$w/Plugins" "$p" "$t"/Data/Game/Loco/eng.all
    for f in Old.upk AssetPackageCache.bin TextureFileCacheManifest.bin; do echo game > "$p/$f"; done; for f in a b; do echo game > "$t"/Data/Game/Loco/eng.all/$f.string; done
    if [ $c != nothing ]; then d="$t"/Data/content; mkdir -p "$d"/Loco/eng.all; for f in New.upk UC__Other_SF.upk AssetPackageCache.bin TextureFileCacheManifest.bin Loco/eng.all/a.string; do echo "ours      " > "$d/$f"; done; fi
    cp build/host.exe "$w"; cp build/ContentFolder.dll "$w"/Plugins; echo "== $c"
    (cd "$w" && ./host.exe 'Plugins\ContentFolder.dll' "$1" $c); [ $? = 0 ] || bad=1; sed 's/^/     log: /' "$w"/Plugins/ContentFolder.log 2>/dev/null
done
[ $bad = 0 ] && echo "ALL GOOD" || echo "SOMETHING IS WRONG"; exit $bad
