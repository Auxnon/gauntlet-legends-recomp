//! The command line.

use std::ffi::OsString;
use std::path::PathBuf;

pub const USAGE: &str = "\
Usage: GauntletRecompiled [options] <path to Gauntlet Legends (US) .z64>

Online play, for up to four players with the same ROM and the same version of this program:
  --host[=<port>]     host a game on this UDP port (6464 if not given)
  --join <address>    join the game at this address (or <address>:<port>), at any time
  --delay <frames>    fixed input delay, instead of one that fits the connection

Each player uses their own first controller or the keyboard.";

const DEFAULT_PORT: u16 = 6464;
const MAX_DELAY: u32 = 30;

#[derive(Debug, Default, PartialEq, Eq)]
pub struct Options {
    pub rom: PathBuf,
    pub host: Option<u16>,
    pub join: Option<String>,
    pub delay: Option<u32>,
}

impl Options {
    /// Reads the arguments (without the program's name). `None` if they ask for help.
    pub fn parse(arguments: impl IntoIterator<Item = OsString>) -> Result<Option<Self>, String> {
        let mut arguments = arguments.into_iter();
        let mut options = Self::default();
        let mut rom = None;
        while let Some(argument) = arguments.next() {
            let Some(option) = argument.to_str().filter(|text| text.starts_with('-')) else {
                if let Some(first) = rom.replace(PathBuf::from(&argument)) {
                    let (first, second) = (first.display(), argument.display());
                    return Err(format!(
                        "More than one ROM given: {first} and {second}.\n\n{USAGE}"
                    ));
                }
                continue;
            };
            let (name, value) = match option.split_once('=') {
                Some((name, value)) => (name, Some(value.to_owned())),
                None => (option, None),
            };
            let mut needed = |value: Option<String>| {
                value
                    .or_else(|| arguments.next()?.into_string().ok())
                    .filter(|value| !value.is_empty())
                    .ok_or_else(|| format!("{name} needs a value.\n\n{USAGE}"))
            };
            match name {
                "--help" | "-h" => return Ok(None),
                "--host" => {
                    options.host = Some(match value {
                        None => DEFAULT_PORT,
                        Some(port) => port
                            .parse()
                            .ok()
                            .filter(|&port| port > 1)
                            .ok_or(format!("--host: no such port: {port}"))?,
                    });
                }
                "--join" => options.join = Some(needed(value)?),
                "--delay" => {
                    let frames = needed(value)?.parse().ok();
                    options.delay = Some(frames.filter(|&frames| frames <= MAX_DELAY).ok_or(
                        format!("--delay takes a number of frames from 0 to {MAX_DELAY}."),
                    )?);
                }
                _ => return Err(format!("Unknown option {name}.\n\n{USAGE}")),
            }
        }
        if options.host.is_some() && options.join.is_some() {
            return Err("Choose one of --host and --join.".to_owned());
        }
        options.rom = rom.ok_or(USAGE)?;
        Ok(Some(options))
    }

    /// The setting of the runtime's lockstep mode that an option stands for, by the name of its
    /// environment variable (`recomp_lockstep::config`).
    pub fn variable(&self, name: &str) -> Option<String> {
        let online = self.host.is_some() || self.join.is_some();
        match name {
            "RECOMP_NET_HOST" if online => Some(self.host.map_or(String::new(), |p| p.to_string())),
            "RECOMP_NET_JOIN" if online => Some(self.join.clone().unwrap_or_default()),
            "RECOMP_NET_DELAY" if online => self.delay.map(|frames| frames.to_string()),
            _ => None,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use recomp_lockstep::config::Config;
    use recomp_lockstep::net::link::Role;

    fn parse(arguments: &str) -> Result<Option<Options>, String> {
        Options::parse(arguments.split_whitespace().map(OsString::from))
    }

    fn online(arguments: &str) -> Option<(Role, Option<u32>)> {
        let options = parse(arguments).unwrap().unwrap();
        // As if both were also in the environment.
        let config = Config::from_vars(|name| {
            options
                .variable(name)
                .or_else(|| (name == "RECOMP_NET_JOIN").then(|| "elsewhere".to_owned()))
        });
        config.unwrap().net.map(|net| (net.role, net.delay))
    }

    #[test]
    fn a_rom_alone_is_a_local_game() {
        let options = parse("game.z64").unwrap().unwrap();
        assert_eq!(options.rom, PathBuf::from("game.z64"));
        assert_eq!(options.variable("RECOMP_NET_HOST"), None);
        // The environment's then.
        assert_eq!(
            online("game.z64"),
            Some((Role::Join("elsewhere".into()), None))
        );
    }

    #[test]
    fn hosting_and_joining() {
        assert_eq!(online("--host game.z64"), Some((Role::Host(6464), None)));
        assert_eq!(
            online("game.z64 --host=7000 --delay 3"),
            Some((Role::Host(7000), Some(3)))
        );
        for join in ["--join a.b:7 game.z64", "game.z64 --join=a.b:7"] {
            assert_eq!(online(join), Some((Role::Join("a.b:7".into()), None)));
        }
    }

    #[test]
    fn mistakes_are_explained() {
        for (arguments, error) in [
            ("", "Usage"),
            ("--host", "Usage"),
            ("a b", "More than one ROM given: a and b"),
            ("--hots a", "Unknown option --hots"),
            ("a --join", "--join needs a value"),
            ("a --join=", "--join needs a value"),
            ("a --host=0", "no such port: 0"),
            ("a --host=65536", "no such port"),
            ("a --host=", "no such port"),
            ("a --delay 31", "from 0 to 30"),
            ("a --delay -1", "from 0 to 30"),
            ("a --host --join b", "Choose one"),
        ] {
            let e = parse(arguments).unwrap_err();
            assert!(e.contains(error), "{arguments}: {e}");
        }
        assert_eq!(parse("a --help"), Ok(None));
        assert_eq!(parse("-h"), Ok(None));
    }
}
