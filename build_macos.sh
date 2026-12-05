#!/bin/zsh
set -euo pipefail
cd "${0:A:h}"
cmake -S psprecomp -B build/recomp -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/recomp --target allegrexrecomp -j 4
mkdir -p build/gen
G=build/gen/recomp_funcs.c
# The game's EBOOT.BIN: in the repository's top folder, or else the one in the game folder
EB=EBOOT.BIN
[[ -f $EB ]] || EB=build/PSP2i_macOS/EBOOT.BIN
if [[ ! -f $G || $EB -nt $G || port/hooks.txt -nt $G || port/fixes.txt -nt $G || port/switches.txt -nt $G ]]; then
    build/recomp/tools/allegrexrecomp/allegrexrecomp emit $EB build/gen recomp --hooks port/hooks.txt --fixes port/fixes.txt --switches port/switches.txt
fi
# ./build_macos.sh             the game with online play, and the server (there is no offline build)
# Everything needed to play ends up in build/PSP2i_macOS/; put your EBOOT.BIN, game .iso
# and NPJH50332/ save folder in the root of that folder (see README.md).
OUT=build/macos
EXTRA=(-DENABLE_MMO_NET=ON -DBUILD_DEDICATED_SERVER=ON)
cmake -S port/macos -B $OUT -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$(brew --prefix)" "${EXTRA[@]}"
cmake --build $OUT -j 4

# The game folder: the programs; the server and its config/ (Terms of Use, Notices, rates, drop
# tables: defaults copied once, edited ones kept; the item spawner's pictures, generated, always updated).
DIST=build/PSP2i_macOS
mkdir -p $DIST
cp $OUT/psp2i $OUT/libpsp2i_atrac.dylib $DIST/
[[ -f EBOOT.BIN && ! -f $DIST/EBOOT.BIN ]] && cp EBOOT.BIN $DIST/
if [[ -f $OUT/server/psp2i_server ]]; then
    mkdir -p $DIST/server/config
    cp $OUT/server/psp2i_server $DIST/server/
    for f in server/config/*; do [[ -f $DIST/server/config/${f:t} ]] || cp $f $DIST/server/config/; done
    cp server/config/item_icons.json server/config/item_icons.jpg server/config/item_previews_*.jpg(N) $DIST/server/config/   # generated: always the latest
fi
echo "Built $DIST: run $DIST/psp2i$([[ -f $DIST/server/psp2i_server ]] && echo " (server: cd $DIST/server && ./psp2i_server)")"
