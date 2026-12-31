//! Compiles the recompiled game (`RecompiledFuncs/`) and its audio microcode
//! (`generated/aspMain.cpp`), and turns `generated/segments.h` into Rust constants. All come
//! from the player's ROM; the README says how to make them.

use std::collections::BTreeSet;
use std::fmt::Write;
use std::path::{Path, PathBuf};
use std::{env, fs};

const GAME: &str = "RecompiledFuncs";
const SEGMENTS: &str = "generated/segments.h";
const AUDIO_MICROCODE: &str = "generated/aspMain.cpp";
/// The runtime's repo: `recomp.h`, and what goes with the recompiler's tables.
const RUNTIME: &str = "../n64recomp";

fn main() {
    for path in [GAME, SEGMENTS, AUDIO_MICROCODE] {
        println!("cargo::rerun-if-changed={path}");
        if !Path::new(path).exists() {
            println!("cargo::error={path} is missing: see \"Generate and recompile\" in README.md");
            return;
        }
    }

    let mut sources: Vec<PathBuf> = fs::read_dir(GAME)
        .expect("read the recompiled game")
        .map(|entry| entry.expect("read the recompiled game").path())
        .filter(|path| path.extension().is_some_and(|extension| extension == "c"))
        .collect();
    sources.sort();
    let sections = format!("{RUNTIME}/rust/recomp-runtime/c/sections.c");
    println!("cargo::rerun-if-changed={sections}");
    println!("cargo::rerun-if-changed={RUNTIME}/rust/recomp-runtime/include");
    println!("cargo::rerun-if-changed={RUNTIME}/include/recomp.h");

    let out = PathBuf::from(env::var_os("OUT_DIR").expect("cargo sets it"));
    fs::write(out.join("calls.h"), declare_calls(&sources)).expect("write the declarations");

    let wasm = env::var("CARGO_CFG_TARGET_FAMILY").is_ok_and(|family| family.contains("wasm"));
    let mut build = cc::Build::new();
    // The recompiler's code is written for clang.
    if env::var_os("CC").is_none() {
        build.compiler("clang");
    }
    build
        .files(&sources)
        .file(&sections)
        .include(GAME)
        .include(format!("{RUNTIME}/include"))
        .include(format!("{RUNTIME}/rust/recomp-runtime/include"))
        .flag("-include")
        .flag(out.join("calls.h"))
        .std("c23")
        .opt_level(2)
        .define("NDEBUG", None)
        .flag("-fno-strict-aliasing")
        .warnings(false);
    if wasm {
        // The few C headers that recomp.h needs, in place of a whole C library.
        build
            .include(format!("{RUNTIME}/rust/recomp-runtime/include/wasm"))
            .flag("-ffreestanding");
        if env::var_os("AR").is_none() {
            build.archiver("llvm-ar");
        }
    } else {
        // For the game's threads, which end by unwinding.
        build.flag("-fexceptions");
    }
    build.compile("recompiled");
    compile_audio_microcode(&out, wasm);

    let segments = fs::read_to_string(SEGMENTS).expect("read the segments");
    fs::write(out.join("segments.rs"), segment_constants(&segments)).expect("write the segments");
}

/// The audio microcode, which RSPRecomp writes in C++, with the runtime's RSP (its vector unit is
/// N64ModernRuntime's). It needs no C++ library: none is linked, and for WebAssembly the runtime
/// has stand-ins for the two headers it includes.
fn compile_audio_microcode(out: &Path, wasm: bool) {
    let runner = format!("{RUNTIME}/rust/recomp-runtime/c/rsp.cpp");
    println!("cargo::rerun-if-changed={runner}");
    // The microcode's function has C++'s name: this gives it one Rust can call.
    let glue = out.join("audio_microcode.cpp");
    fs::write(
        &glue,
        "#include \"librecomp/rsp.hpp\"\n\
         RspExitReason aspMain(uint8_t* rdram, uint32_t ucode_addr);\n\
         extern \"C\" int32_t gauntlet_audio_microcode(uint8_t* rdram, const uint32_t* task) {\n\
         \x20   return recomp_rsp_run(rdram, task, aspMain);\n\
         }\n",
    )
    .expect("write the microcode's glue");

    let mut build = cc::Build::new();
    if env::var_os("CXX").is_none() {
        build.compiler("clang++");
    }
    build
        .cpp(true)
        .cpp_link_stdlib(None)
        .files([Path::new(AUDIO_MICROCODE), Path::new(&runner), &glue])
        .include(format!("{RUNTIME}/include"))
        .include(format!("{RUNTIME}/rust/recomp-runtime/include"))
        .std("c++20")
        .opt_level(2)
        .define("NDEBUG", None)
        .flag("-fno-strict-aliasing")
        .flag("-fno-exceptions")
        .flag("-fno-rtti")
        .warnings(false);
    if wasm {
        build
            .include(format!("{RUNTIME}/rust/recomp-runtime/include/wasm"))
            .flag("-nostdinc++")
            .flag("-isystem")
            .flag(format!("{RUNTIME}/rust/recomp-runtime/include/wasm/c++"))
            .flag("-ffreestanding");
        if env::var_os("AR").is_none() {
            build.archiver("llvm-ar");
        }
    } else if env::var("CARGO_CFG_TARGET_ARCH").is_ok_and(|arch| arch == "x86_64") {
        // The vector unit's SSE path; x86-64 machines without SSE4.1 are older than the rest
        // of what this needs.
        build.flag("-msse4.1");
    }
    build.compile("audio_microcode");
}

/// Declares every function the recompiled code calls. Those outside it (the runtime's) it
/// doesn't declare itself, and C's guess at them is wrong: they return nothing, which
/// WebAssembly insists on being told.
fn declare_calls(sources: &[PathBuf]) -> String {
    const ARGUMENTS: &str = "(rdram, ctx);";
    let mut names = BTreeSet::new();
    for source in sources {
        let code = fs::read_to_string(source).expect("read the recompiled code");
        for line in code.lines() {
            let call = line.trim().strip_suffix(ARGUMENTS);
            let is_name = |c: char| c.is_ascii_alphanumeric() || c == '_';
            if let Some(name) = call.filter(|name| name.chars().all(is_name)) {
                names.insert(name.to_owned());
            }
        }
    }
    let mut header = "#include \"recomp.h\"\n".to_owned();
    for name in names {
        writeln!(header, "void {name}(uint8_t* rdram, recomp_context* ctx);")
            .expect("write to a string");
    }
    header
}

/// `#define SEGMENT_GAME_ROM 0x01000000u` and the like, as Rust.
fn segment_constants(header: &str) -> String {
    let mut rust = String::new();
    for line in header.lines() {
        let words: Vec<&str> = line.split_whitespace().collect();
        if let ["#define", name, value] = words[..] {
            let value = value.trim_end_matches('u');
            writeln!(rust, "pub const {name}: u32 = {value};").expect("write to a string");
        }
    }
    rust
}
