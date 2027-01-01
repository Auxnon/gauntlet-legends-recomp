# Gauntlet Legends Recompiled (spike)

An experimental static recompilation of Gauntlet Legends (N64, US) to native PC code,
built on [N64Recomp](https://github.com/N64Recomp/N64Recomp), a
[Rust port](https://github.com/Auxnon/N64Recomp/tree/rust-port) of its runtime
([N64ModernRuntime](https://github.com/N64Recomp/N64ModernRuntime)), and
[fast3d-rs](https://github.com/Auxnon/fast3d-rs/tree/recomp-mm) for the graphics. It uses the
[gauntlet-legends decomp](https://github.com/Drahsid/gauntlet-legends) for symbols and
segment layout.

**Status:** the first level can be played, with sound, by up to four players, also online.
There is no controller pak, so progress can't be saved.
It currently runs only on Linux (the TLB emulation uses `memfd` + `mmap`).

No ROM data is in this repo. You need your own US ROM
(sha1 `0489dcce749c6a5102681d288ed0616a4b94e99d`).

## Building (Linux)

Dependencies (Fedora names): `clang lld llvm cmake vulkan-loader alsa-lib-devel
systemd-devel binutils-mips64-linux-gnu`, plus [uv](https://docs.astral.sh/uv/) and
[Rust](https://rustup.rs).

### 1. Build the decomp next to this repo

```sh
git clone --recursive https://github.com/Drahsid/gauntlet-legends ../gauntlet-legends
cd ../gauntlet-legends
git apply ../gauntlet-legends-recomp/tools/patches/decomp-glz-kwargs.patch
cp /path/to/baserom.z64 files/baserom.z64
uv venv && uv pip install -r requirements.txt 'splat64[mips]==0.40.0'
uv run python ./build.py setup
uv run python ./build.py
cd -
```

splat 0.50 generates symbol files that don't link, so pin 0.40.0. On Fedora the MIPS
binutils are named `mips64-linux-gnu-*`; the decomp expects `mips-linux-gnu-*`, so symlink
each tool into `~/.local/bin`, and make `mips-linux-gnu-ld` a wrapper:

```sh
#!/bin/sh
exec /usr/bin/mips64-linux-gnu-ld -m elf32btsmip "$@"
```

The build must end with a matching `build/gauntlet.z64`.

### 2. Build the tools

```sh
git submodule update --init --recursive
uv tool install cmake
cmake -S tools/N64Recomp -B tools/N64Recomp/build -DCMAKE_BUILD_TYPE=Release
cmake --build tools/N64Recomp/build -j6
git -C tools/n64sym apply ../patches/n64sym-no-static.patch
make -C tools/n64sym
```

### 3. Generate and recompile

```sh
mkdir -p generated
tools/n64sym/bin/n64sym ../gauntlet-legends/files/game -s -t -h 0xE0000400 -o generated/n64sym.game.txt
uv run --no-project --with pyelftools python tools/elf2syms.py ../gauntlet-legends generated --libultra generated/n64sym.game.txt
tools/find_unrecompilable.sh
tools/N64Recomp/build/RSPRecomp aspMain.us.toml
```

This writes `generated/` (synthetic ROM + symbols, and the audio microcode as
`generated/aspMain.cpp`) and `RecompiledFuncs/`, both derived from the ROM and gitignored.

### 4. Build and run

The Rust parts come from the
[n64recomp fork](https://github.com/Auxnon/N64Recomp/tree/rust-port), checked out next to this
repo as `n64recomp`:

```sh
git clone --recursive -b rust-port https://github.com/Auxnon/N64Recomp ../n64recomp
cargo build --release
target/release/GauntletRecompiled ../gauntlet-legends/files/baserom.z64
```

Any byte order of the ROM will do (`.z64`, `.v64` or `.n64`). Saves go into
`~/.local/share/gauntlet-recomp`.

Controls: arrows = stick, X = A, C = B, Z = Z, Enter = Start, A/S = L/R, IJKL = C buttons.
Up to four gamepads: the first shares port 1 with the keyboard, the others are ports 2 to 4
in the order they were connected (`[input] ... on port N` is logged). Keyboard and gamepads
only count while the game's window has the focus, so with two copies on one machine the same
gamepad plays whichever is focused.

For testing several players without four pads:
- `GAUNTLET_PORTS=4` reports four controllers connected; ports without a pad answer with
  nothing pressed.
- `GAUNTLET_KEYBOARD_PORT=2` moves the keyboard to port 2 (1 to 4).
- `GAUNTLET_INPUT_SCRIPT="2:A,4.5:START@2"` presses buttons at set times (seconds), on the
  keyboard's port or the port after `@`.
- `GAUNTLET_LOG_INPUT=1` logs button changes per port.

It runs natively on Wayland, and on X11 without it; set `RECOMP_WINDOW_SYSTEM=x11` to force
XWayland.

## Playing online

One player hosts, and up to three join, at any time:

```sh
target/release/GauntletRecompiled --host ../gauntlet-legends/files/baserom.z64
target/release/GauntletRecompiled --join 192.168.1.20 ../gauntlet-legends/files/baserom.z64
```

- Everyone plays with their own first controller or keyboard, and presses A on the character
  screen to get a hero. Everyone needs the same ROM and the same version of both repos.
- The host's **UDP port 6464** must be reachable: that is so on a home network or a VPN such as
  Tailscale (check the host's firewall); over the internet, forward it on the host's router.
  `--host=<port>` picks another, and then it's `--join <address>:<port>`.
- The game picks an input delay that fits the connection. `--delay <frames>` sets it.
- Lines starting with `[net]` say who joined and left, and how the connection is.
- If the host quits, the others play on alone.
- Someone who joins a game that has gone on for a while gets the host's game, which takes a
  second or two, rather than playing it all through.

`tools/online-check.sh` plays two copies against each other on one machine, makes one go wrong
on purpose, and checks that they end up the same. `tools/join-check.sh` has players join a game
20 minutes in, and checks that they are in at once and in step.

## WebAssembly

The game also runs in a browser with WebGPU, so far without saves:

```bash
rustup target add wasm32-wasip1-threads wasm32-unknown-unknown   # once; also needs node and wasm-pack
tools/web.sh                                                     # builds it, and says where it is
```

On Linux, Chrome may need telling to use the graphics card (its own profile, as a running Chrome
ignores the rest):

```bash
google-chrome --user-data-dir="$HOME/.cache/gauntlet-chrome" --enable-unsafe-webgpu \
    --ozone-platform=x11 --enable-features=Vulkan --use-angle=vulkan http://localhost:8064/
```

The page asks for the ROM, which stays in the browser. The controls are the same as on the desktop;
a browser only sees a gamepad once a button on it is pressed. Sound starts with the Start button,
as browsers only let a page make sound after a click.

On a phone or tablet, buttons appear over the picture once the screen is touched: a stick, A, B,
Z, R and Start, which the game takes for a gamepad. The button in the middle makes them small.

One player can host a game there and others join with the code it shows, at any time. From other
machines browsers want the page over HTTPS: `tools/web.sh pack` makes an archive for a server, and
`deploy/AGENT.md` says how to run it behind one, with an access code. Browsers then connect to the
host directly (WebRTC) where their networks let them, and through the server otherwise; the
console says which.

`target/web/site` holds the recompiled game, so it isn't to be published.

`tools/wasm-check.sh` runs the game in Node, without a picture, and checks that its memory is the
same after every frame as on this machine.

## Layout

- `tools/elf2syms.py`: merges the decomp's ELFs into a synthetic ROM and N64Recomp symbol
  file, with extra function discovery (jal targets, function pointers, branch targets).
- `gauntlet.us.toml`: N64Recomp config, including instruction patches and the ignored list
  that `tools/find_unrecompilable.sh` maintains.
- `aspMain.us.toml`: RSPRecomp config for the audio microcode, which isn't libultra's usual one.
- `build.rs`: compiles `RecompiledFuncs/` and the audio microcode, the only C and C++ in the
  program. The microcode needs no C++ library; its vector unit is N64ModernRuntime's, from
  `recomp-runtime`.
- `src/main.rs`, `src/options.rs`: starting the game, and its command line.
- `src/input.rs`, `src/devices.rs`: the controllers; keyboard and gamepads.
- `src/boot.rs`: native replacement for the boot loader, which drives PI DMA directly.
- `src/functions.rs`: native versions of functions the recompiler can't translate.
- The rest, such as the TLB emulation (the game runs at `0xE0xxxxxx`), is `recomp-runtime` in
  `n64recomp`.

## License

GPL-3.0.
