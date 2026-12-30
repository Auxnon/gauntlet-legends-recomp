//! The keyboard and gamepads as N64 controllers.
//!
//! Keyboard: arrows = stick, X = A, C = B, Z = Z, Enter = Start, A/S = L/R, IJKL = C buttons. Up
//! to four gamepads: the first shares port 1 with the keyboard, the others are ports 2 to 4 in
//! the order they were connected. Input only counts while the game's window has the focus, so
//! several copies can share a desk.
//!
//! For testing:
//!
//! - `GAUNTLET_PORTS=<1-4>` reports that many controllers connected even without gamepads (the
//!   extra ports answer with nothing pressed).
//! - `GAUNTLET_KEYBOARD_PORT=<1-4>` moves the keyboard to another port, so one person can play
//!   any player.
//! - `GAUNTLET_INPUT_SCRIPT="10:A,12.5:START@2"` holds each button for 0.2 s, that many seconds
//!   after the game first asks, on the keyboard's port or the one after `@`.
//! - `GAUNTLET_LOG_INPUT=1` logs each port's buttons when they change.

use std::sync::OnceLock;
use std::sync::atomic::{AtomicU16, Ordering};
use std::time::Instant;

use recomp_runtime::host::Controller;
use recomp_shell::keys::usage;
use recomp_shell::pads::{self, Pad};
use recomp_shell::window::{self, KeyCode};

const PORTS: usize = 4;

/// libultra's controller buttons.
mod button {
    pub const A: u16 = 0x8000;
    pub const B: u16 = 0x4000;
    pub const Z: u16 = 0x2000;
    pub const START: u16 = 0x1000;
    pub const UP: u16 = 0x0800;
    pub const DOWN: u16 = 0x0400;
    pub const LEFT: u16 = 0x0200;
    pub const RIGHT: u16 = 0x0100;
    pub const L: u16 = 0x0020;
    pub const R: u16 = 0x0010;
    pub const C_UP: u16 = 0x0008;
    pub const C_DOWN: u16 = 0x0004;
    pub const C_LEFT: u16 = 0x0002;
    pub const C_RIGHT: u16 = 0x0001;
}

const KEYS: [(KeyCode, u16); 10] = [
    (KeyCode::KeyX, button::A),
    (KeyCode::KeyC, button::B),
    (KeyCode::KeyZ, button::Z),
    (KeyCode::Enter, button::START),
    (KeyCode::KeyA, button::L),
    (KeyCode::KeyS, button::R),
    (KeyCode::KeyI, button::C_UP),
    (KeyCode::KeyK, button::C_DOWN),
    (KeyCode::KeyJ, button::C_LEFT),
    (KeyCode::KeyL, button::C_RIGHT),
];

/// By the bits of [`Pad::buttons`].
const PAD_BUTTONS: [(u32, u16); 9] = [
    (pads::SOUTH, button::A),
    (pads::WEST, button::B),
    (pads::START, button::START),
    (pads::L1, button::Z),
    (pads::R1, button::R),
    (pads::UP, button::UP),
    (pads::DOWN, button::DOWN),
    (pads::LEFT, button::LEFT),
    (pads::RIGHT, button::RIGHT),
];

/// The buttons a script can press.
const NAMES: [(&str, u16); 10] = [
    ("A", button::A),
    ("B", button::B),
    ("Z", button::Z),
    ("START", button::START),
    ("L", button::L),
    ("R", button::R),
    ("UP", button::UP),
    ("DOWN", button::DOWN),
    ("LEFT", button::LEFT),
    ("RIGHT", button::RIGHT),
];

/// How long a script holds a button, in seconds.
const PRESS_SECONDS: f64 = 0.2;

#[derive(Debug, PartialEq)]
struct Press {
    /// In seconds.
    at: f64,
    button: u16,
    port: usize,
}

/// What the environment asks for.
#[derive(Debug, Default, PartialEq)]
struct Settings {
    /// From 0.
    keyboard_port: usize,
    /// How many ports have a controller, gamepad or not.
    ports: usize,
    script: Vec<Press>,
    log: bool,
}

impl Settings {
    fn from_vars(var: impl Fn(&str) -> Option<String>) -> Result<Self, String> {
        let port = |name: &str| match var(name) {
            None => Ok(1),
            Some(value) => port_number(&value).ok_or(format!("{name} is 1 to 4, not {value}")),
        };
        let keyboard_port = port("GAUNTLET_KEYBOARD_PORT")? - 1;
        let script = var("GAUNTLET_INPUT_SCRIPT").unwrap_or_default();
        let presses = script.split(',').filter(|item| !item.trim().is_empty());
        Ok(Self {
            keyboard_port,
            ports: port("GAUNTLET_PORTS")?,
            script: presses
                .map(|item| {
                    parse_press(item.trim(), keyboard_port).ok_or(format!(
                        "GAUNTLET_INPUT_SCRIPT: {item} isn't <seconds>:<button>[@<port>]"
                    ))
                })
                .collect::<Result<_, _>>()?,
            log: var("GAUNTLET_LOG_INPUT").is_some(),
        })
    }

    /// The buttons the script holds at this time.
    fn scripted(&self, port: usize, seconds: f64) -> u16 {
        self.script
            .iter()
            .filter(|press| press.port == port)
            .filter(|press| (press.at..press.at + PRESS_SECONDS).contains(&seconds))
            .fold(0, |buttons, press| buttons | press.button)
    }
}

fn port_number(text: &str) -> Option<usize> {
    text.trim()
        .parse()
        .ok()
        .filter(|port| (1..=PORTS).contains(port))
}

fn parse_press(item: &str, keyboard_port: usize) -> Option<Press> {
    let (at, button) = item.split_once(':')?;
    let (button, port) = match button.split_once('@') {
        Some((button, port)) => (button, port_number(port)? - 1),
        None => (button, keyboard_port),
    };
    let &(_, button) = NAMES.iter().find(|(name, _)| *name == button)?;
    let at = at.parse().ok()?;
    Some(Press { at, button, port })
}

static SETTINGS: OnceLock<Settings> = OnceLock::new();

/// Reads the settings from the environment. Before the game starts.
pub fn init() -> Result<(), String> {
    let settings = Settings::from_vars(|name| std::env::var(name).ok())?;
    let _ = SETTINGS.set(settings);
    Ok(())
}

/// What the keyboard presses.
fn keyboard(held: impl Fn(KeyCode) -> bool) -> Controller {
    let axis = |positive, negative| f32::from(held(positive)) - f32::from(held(negative));
    Controller {
        buttons: KEYS
            .iter()
            .filter(|(key, _)| held(*key))
            .fold(0, |buttons, (_, button)| buttons | button),
        stick_x: axis(KeyCode::ArrowRight, KeyCode::ArrowLeft),
        stick_y: axis(KeyCode::ArrowUp, KeyCode::ArrowDown),
    }
}

fn gamepad(pad: &Pad) -> Controller {
    Controller {
        buttons: PAD_BUTTONS
            .iter()
            .filter(|(bit, _)| pad.buttons & bit != 0)
            .fold(0, |buttons, (_, button)| buttons | button),
        stick_x: pad.left_x,
        stick_y: pad.left_y,
    }
}

/// Both at once.
fn together(a: Controller, b: Controller) -> Controller {
    Controller {
        buttons: a.buttons | b.buttons,
        stick_x: (a.stick_x + b.stick_x).clamp(-1.0, 1.0),
        stick_y: (a.stick_y + b.stick_y).clamp(-1.0, 1.0),
    }
}

/// Logs a port's buttons if they changed.
fn log(port: usize, buttons: u16) {
    static LAST: [AtomicU16; PORTS] = [const { AtomicU16::new(0) }; PORTS];
    if LAST[port].swap(buttons, Ordering::Relaxed) != buttons {
        eprintln!("[input] port {} buttons {buttons:#06X}", port + 1);
    }
}

/// The controller on a port, if there is one.
pub fn controller(port: usize) -> Option<Controller> {
    static START: OnceLock<Instant> = OnceLock::new();
    let settings = SETTINGS.get()?;
    let pad = pads::pad(port);
    let has_keyboard = port == settings.keyboard_port;
    if !has_keyboard && port >= settings.ports && pad.is_none() {
        return None;
    }
    let mut controller = Controller::default();
    if window::focused() {
        if has_keyboard {
            let held = |key| usage(key).is_some_and(window::key_held);
            controller = together(controller, keyboard(held));
        }
        if let Some(pad) = pad {
            controller = together(controller, gamepad(&pad));
        }
    }
    if !settings.script.is_empty() {
        let seconds = START.get_or_init(Instant::now).elapsed().as_secs_f64();
        controller.buttons |= settings.scripted(port, seconds);
    }
    if settings.log {
        log(port, controller.buttons);
    }
    Some(controller)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn settings(vars: &[(&str, &str)]) -> Result<Settings, String> {
        Settings::from_vars(|name| {
            let var = vars.iter().find(|(n, _)| *n == name);
            var.map(|(_, value)| (*value).to_owned())
        })
    }

    #[test]
    fn scripts_press_buttons_for_a_moment() {
        let s = settings(&[
            ("GAUNTLET_KEYBOARD_PORT", "3"),
            ("GAUNTLET_INPUT_SCRIPT", "10:A, 12.5:START@2,12.6:B@2"),
        ])
        .unwrap();
        assert_eq!((s.keyboard_port, s.ports, s.log), (2, 1, false));
        assert_eq!(s.scripted(2, 9.9), 0);
        assert_eq!(s.scripted(2, 10.1), button::A);
        assert_eq!(s.scripted(2, 10.3), 0);
        assert_eq!(s.scripted(1, 10.1), 0);
        assert_eq!(s.scripted(1, 12.65), button::START | button::B);
    }

    #[test]
    fn mistakes_in_settings_are_reported() {
        assert_eq!(settings(&[]).unwrap().ports, 1);
        for bad in [
            ("GAUNTLET_PORTS", "5"),
            ("GAUNTLET_PORTS", "0"),
            ("GAUNTLET_KEYBOARD_PORT", "x"),
            ("GAUNTLET_INPUT_SCRIPT", "10"),
            ("GAUNTLET_INPUT_SCRIPT", "10:Q"),
            ("GAUNTLET_INPUT_SCRIPT", "10:A@5"),
        ] {
            assert!(settings(&[bad]).unwrap_err().starts_with(bad.0), "{bad:?}");
        }
    }

    #[test]
    fn keys_and_gamepads_add_up() {
        let keys =
            keyboard(|key| matches!(key, KeyCode::KeyX | KeyCode::ArrowLeft | KeyCode::ArrowUp));
        assert_eq!(
            (keys.buttons, keys.stick_x, keys.stick_y),
            (button::A, -1.0, 1.0)
        );
        let pad = gamepad(&Pad {
            buttons: pads::L1 | pads::DOWN | pads::EAST,
            left_x: 0.25,
            left_y: 0.5,
            ..Pad::default()
        });
        assert_eq!(pad.buttons, button::Z | button::DOWN);
        let both = together(keys, pad);
        assert_eq!(both.buttons, button::A | button::Z | button::DOWN);
        assert_eq!((both.stick_x, both.stick_y), (-0.75, 1.0));
    }
}
