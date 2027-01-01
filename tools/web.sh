#!/bin/bash
# Builds the game for a browser, and serves it to this machine at the address it prints, or
# packs it for another machine (deploy/AGENT.md).
#
# tools/web.sh [<port>]
# tools/web.sh pack
set -eu
cd "$(dirname "$0")/.."
target=wasm32-wasip1-threads
wasm=../n64recomp/rust/wasm
cargo build --release --no-default-features --features web --target $target --target-dir target/web
export KEYS="Keyboard: arrows to move, X = A, C = B, Z = Z, Enter = Start, A and S = L and R, \
I J K L = C buttons."
# On a touch screen, as a gamepad's buttons are (src/devices.rs).
export TOUCH="0=A 2=B 4=Z 5=R 9=Start"
$wasm/build.sh target/web/$target/release/GauntletRecompiled.wasm "Gauntlet Legends" target/web/site
if [ "${1:-}" = pack ]; then
    rm -rf target/web/server
    mkdir target/web/server
    cp $wasm/{serve,site,relay}.mjs target/web/server
    tar -C target/web --owner=0 --group=0 --exclude=.gitignore -czf target/web/gauntlet-web.tar.gz site server
    echo "target/web/gauntlet-web.tar.gz: it has the game's code, so it's not to be published"
    exit
fi
exec node $wasm/serve.mjs target/web/site "$@"
