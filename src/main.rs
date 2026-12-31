//! Gauntlet Legends, recompiled: `GauntletRecompiled <path to Gauntlet Legends (US) .z64>`.
//!
//! No launcher: the ROM's path comes from the command line ([`options`]) and the game starts
//! immediately. The runtime is recomp-runtime, and the game's own code is the C in
//! `RecompiledFuncs/`. This has what is particular to the game:
//!
//! - [`input`] and [`devices`]: the keyboard and gamepads as its controllers.
//! - [`boot`]: loads the game's main program, which its own loader can't.
//! - [`functions`]: functions the recompiler can't translate.

#![deny(unsafe_code)]

mod boot;
#[cfg_attr(not(any(feature = "desktop", feature = "web")), path = "no_devices.rs")]
mod devices;
mod functions;
mod input;
mod options;

use std::path::PathBuf;
use std::process::ExitCode;

use recomp_abi::GuestMemory;
use recomp_lockstep::config::Config;
use recomp_runtime::cxx::SaveType;
use recomp_runtime::host::rom::{self, Expected};
use recomp_runtime::host::{self, Game, functions::load_overlays};
use recomp_runtime::sched::tasks::OsTask;

use options::Options;

/// Where the parts of the game are in the ROM that was recompiled, and in memory.
#[allow(dead_code)]
mod segments {
    include!(concat!(env!("OUT_DIR"), "/segments.rs"));
}

const TITLE: &str = "Gauntlet Legends: Recompiled";

const ROM: Expected = Expected {
    hash: 0x8884_5DB2_CBC3_4EE7,
    name: "GAUNTLET LEGENDS",
};

/// libultra's `M_AUDTASK`.
const AUDIO_TASK: u32 = 2;

/// `RspExitReason::Broke`: the microcode ended as it should.
const MICROCODE_DONE: i32 = 1;

/// Runs the audio microcode (`aspMain.us.toml`) for audio tasks. Graphics tasks never come here.
fn rsp_task(mem: &GuestMemory, task: &OsTask) -> bool {
    if task.task_type() != AUDIO_TASK {
        return false;
    }
    #[allow(unsafe_code)]
    // SAFETY: `mem` is the game's memory, which the microcode reads and writes only through the
    // game's own mapping, and `task` holds the 16 words it reads.
    let exit = unsafe {
        unsafe extern "C" {
            fn gauntlet_audio_microcode(rdram: *mut u8, task: *const u32) -> i32;
        }
        gauntlet_audio_microcode(mem.as_ptr(), task.words.as_ptr())
    };
    if exit != MICROCODE_DONE {
        static TOLD: std::sync::Once = std::sync::Once::new();
        TOLD.call_once(|| eprintln!("The audio microcode stopped early (exit reason {exit})."));
    }
    true
}

/// The game decompresses its own code, main program and levels, rather than loading it from the
/// ROM, so the runtime never sees it load. None of it overlaps: all of it can be there at once.
fn prepare(_mem: &GuestMemory) {
    use segments::*;
    functions::add();
    for (rom, address, size) in [
        (
            SEGMENT_GAME_ENTRY_KSEG0_ROM,
            SEGMENT_GAME_ENTRY_KSEG0_VRAM,
            SEGMENT_GAME_ENTRY_KSEG0_SIZE,
        ),
        (SEGMENT_GAME_ROM, SEGMENT_GAME_VRAM, SEGMENT_GAME_SIZE),
        (
            SEGMENT_TRANSITIONS_ROM,
            SEGMENT_TRANSITIONS_VRAM,
            SEGMENT_TRANSITIONS_SIZE,
        ),
        (SEGMENT_TOWER_ROM, SEGMENT_TOWER_VRAM, SEGMENT_TOWER_SIZE),
        (SEGMENT_BOSS_ROM, SEGMENT_BOSS_VRAM, SEGMENT_BOSS_SIZE),
    ] {
        load_overlays(rom, address as i32, size);
    }
}

/// Where saves go. Created if it isn't there.
fn data_folder() -> Result<PathBuf, String> {
    let variable = |name| std::env::var_os(name).map(PathBuf::from);
    let folder = variable("XDG_DATA_HOME")
        .filter(|path| path.is_absolute())
        .or_else(|| Some(variable("HOME")?.join(".local/share")))
        .ok_or("neither XDG_DATA_HOME nor HOME is set")?
        .join("gauntlet-recomp/GauntletLegendsRecompiled");
    std::fs::create_dir_all(&folder)
        .map_err(|e| format!("can't create {}: {e}", folder.display()))?;
    Ok(folder)
}

fn play(options: &Options) -> Result<(), String> {
    let lockstep =
        Config::from_vars(|name| options.variable(name).or_else(|| std::env::var(name).ok()))?;
    input::init()?;
    let rom = rom::read(&options.rom, &ROM).map_err(|e| {
        format!(
            "{}: {e}.\nThis needs Gauntlet Legends (US), sha1 \
             0489dcce749c6a5102681d288ed0616a4b94e99d.",
            options.rom.display()
        )
    })?;
    let game = Game {
        title: TITLE,
        app_id: "GauntletRecompiled",
        window: (1280, 960),
        id: "gauntlet.n64.us",
        save_type: SaveType::AllowAll,
        entrypoint: segments::SEGMENT_BOOT_VRAM,
        prepare,
        controller: input::controller,
        rsp_task,
    };
    host::run(game, rom, data_folder()?, lockstep)
}

fn main() -> ExitCode {
    let options = match Options::parse(std::env::args_os().skip(1)) {
        Ok(Some(options)) => options,
        Ok(None) => {
            println!("{}", options::USAGE);
            return ExitCode::SUCCESS;
        }
        Err(e) => {
            eprintln!("{e}");
            return ExitCode::FAILURE;
        }
    };
    match play(&options) {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("{e}");
            ExitCode::FAILURE
        }
    }
}
