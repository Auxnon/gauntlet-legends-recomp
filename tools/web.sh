#!/bin/bash
# Builds the game for a browser and serves it to this machine, at the address it prints.
#
# tools/web.sh [<port>]
set -eu
cd "$(dirname "$0")/.."
target=wasm32-wasip1-threads
cargo build --release --no-default-features --features web --target $target --target-dir target/web
export KEYS="Keyboard: arrows to move, X = A, C = B, Z = Z, Enter = Start, A and S = L and R, \
I J K L = C buttons."
../n64recomp/rust/wasm/build.sh target/web/$target/release/GauntletRecompiled.wasm \
    "Gauntlet Legends" target/web/site
exec node ../n64recomp/rust/wasm/serve.mjs target/web/site "$@"
