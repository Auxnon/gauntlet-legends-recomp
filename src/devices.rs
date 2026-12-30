//! The keyboard and gamepads as N64 controllers.
//!
//! Keyboard: arrows = stick, X = A, C = B, Z = Z, Enter = Start, A/S = L/R, IJKL = C buttons. Up
//! to four gamepads: the first shares port 1 with the keyboard, the others are ports 2 to 4 in
//! the order they were connected. Input only counts while the game's window has the focus, so
//! several copies can share a desk.

use recomp_runtime::host::Controller;
use recomp_shell::keys::usage;
use recomp_shell::pads::{self, Pad};
use recomp_shell::window::{self, KeyCode};

use crate::input::{button, together};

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

/// Whether a gamepad is on this port.
pub fn has_pad(port: usize) -> bool {
    pads::pad(port).is_some()
}

/// What is pressed on this port's devices.
pub fn read(port: usize, has_keyboard: bool) -> Controller {
    let mut controller = Controller::default();
    if window::focused() {
        if has_keyboard {
            let held = |key| usage(key).is_some_and(window::key_held);
            controller = together(controller, keyboard(held));
        }
        if let Some(pad) = pads::pad(port) {
            controller = together(controller, gamepad(&pad));
        }
    }
    controller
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

#[cfg(test)]
mod tests {
    use super::*;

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
