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
# starting again with -patchpak: when a build is in the game, once, with everything else as it was
say() { if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "BAD  $1: $2 instead of $3"; bad=1; fi; }
for c in plain record option off loop nobuild; do
    t="build/try/again $c é"; rm -rf "$t"; w="$t"/UnrealEngine3/Binaries/Win64; mkdir -p "$w/Plugins" "$t"/Data/Game "$t/MH Content Creator" "$t"/UnrealEngine3/MarvelGame/CookedPCConsole; echo x > "$t"/Data/Game/Patch.sip; cp build/host.exe "$w"; cp build/ContentFolder.dll "$w"/Plugins
    [ $c = record ] && echo x > "$t/MH Content Creator/in the game.json"; [ $c = record ] || [ $c = nobuild ] || { mkdir -p "$t"/Data/content; echo x > "$t"/Data/content/New.upk; }
    more=(-nosteam "-siteconfigurl=a.b/Site Config.xml"); [ $c = option ] && more+=(-PatchPak); [ $c = off ] && more+=(-nopatchpak); [ $c = loop ] && echo x > "$w"/Plugins/ContentFolder.restart
    want=1; case $c in plain|record) want=2;; esac; echo "== again: $c"
    (cd "$w" && ./host.exe 'Plugins\ContentFolder.dll' "$1" again "${more[@]}" >/dev/null 2>&1); for i in 1 2 3 4 5 6; do sleep 0.5; [ "$(wc -l < "$w"/starts.txt)" = $want ] && [ ! -e "$w"/Plugins/ContentFolder.restart ] && break; done; sleep 0.7
    say "started $want times" "$(wc -l < "$w"/starts.txt | tr -d ' ')" $want
    if [ $want = 2 ]; then say "the same options and the new one" "$(tail -1 "$w"/starts.txt | tr -d '\r')" "$(head -1 "$w"/starts.txt | tr -d '\r') -patchpak"; say "the mark is gone" "$(ls "$w"/Plugins | grep -c restart)" 0; fi
    [ $c = loop ] && say "it says why" "$(grep -c "didn't work" "$w"/Plugins/ContentFolder.log)" 1
done
[ $bad = 0 ] && echo "ALL GOOD" || echo "SOMETHING IS WRONG"; exit $bad
