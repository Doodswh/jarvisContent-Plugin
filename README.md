# Content Folder, a Jarvis plugin

From COA, for Marvel Heroes Omega 1.52 with [Jarvis](https://github.com/Crypto137/Jarvis) 1.1.0 or newer.

The game loads new heroes, icons, maps and texts from one folder of its own, `Data\content`. Nothing in the game's own folders gets replaced, and taking everything out again is deleting that folder.

## Install

1. Put `ContentFolder.dll` in the game's `UnrealEngine3\Binaries\Win64\Plugins`. Make the folder `Plugins` if it isn't there.
2. Copy the folder `content` from a build of MH Content Creator into the game's `Data`.
3. Put the build's `Patch.sip` in the game's `Data\Game`, and start the game the way you always do. The server needs the same `Patch.sip`.

If the build has UI movies (a folder `GFx` in `content`), move that folder to the game's `Data`. Jarvis loads those itself.

Only one build's `content` can be in there at a time, because each build has its own lists. To have several things together, make a collection in MH Content Creator and build that.

MH Content Creator does all of this for you from version 0.53.0: "Put it in my game" on the Test page.

## Starting the game

Jarvis only loads `Patch.sip` when the game is started with `-patchpak`. You don't have to add that yourself. If a build is in the game and the option is missing, the plugin starts the game again with it, a few seconds after the first start. All other options stay the same, and it works from Steam, Bifrost or a shortcut.

To play without the patch once, start the game with `-nopatchpak`.

## When something doesn't load

Look in `ContentFolder.log`, next to the plugin. It says how many files it found, and whether the texture list, packages and texts were loaded. In the game, Jarvis' menu (F8) lists the plugin if it's running.

Tell Doods what went wrong, and send the log along.

## How it works

Jarvis starts plugins after the game has already listed its packages and read its texture list and texts. So the plugin makes the game read those three again with the game's own functions, and from then on opens our copy of every file that is in `Data\content`. It checks first that the game is exactly 1.52.0.1700 and changes nothing if it isn't.

## Build

`build.bat` needs Visual Studio's C++ tools and makes `build\ContentFolder.dll`. `bash test/run.sh <path of MarvelHeroesOmega.exe>` checks it with a stand-in for the game.

MIT license. `src/PluginApi.h` is from Jarvis, © Crypto137, also MIT.
