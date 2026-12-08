//! The dedicated server's program: `sao-server [address]`, by default 0.0.0.0:7777.
//!
//! Until gamemodes decide them, three things come from the environment: `$SAO_SPAWN`, the places players are put in
//! the world, in turn, as `x,y,z,heading;x,y,z,heading` (none: where each player's game has it), and
//! `$SAO_LOADOUT`, the weapons a player is put there with, as `weapon:ammunition,weapon:ammunition` with the game's
//! weapon numbers (none: no weapon). `$SAO_TIME` is the world's clock when the server starts, as `22:30` (none:
//! noon); `$SAO_WEATHER` its weathers, as the game numbers them, each in turn for `$SAO_WEATHER_SECONDS` (none:
//! sunny, 600). `$SAO_ARMOUR` is the armour they're put there with, 0 to 100 (none: 0). `$SAO_COMMANDS=1` lets
//! any player give the test commands in the chat (`/help`): weapons, places, the clock. `$SAO_DRIVER_LOCKS=1`
//! lets a driver's own game ask for its doors to be locked (a test's: no game has a key for it). `$SAO_DIRECTORY`,
//! `$SAO_GAME` and `$SAO_GAME_KEY` list the server in a directory of games (src/announce.rs).

mod announce;

use std::process::ExitCode;
use std::sync::atomic::{AtomicBool, AtomicU32};
use std::sync::Arc;
use std::time::{Duration, Instant};

use sao_server::{Config, Server};

const DEFAULT_ADDRESS: &str = "0.0.0.0:7777";
const REPORT_EVERY: Duration = Duration::from_secs(5);

/// `x,y,z,heading;...`, or what's wrong with it.
fn spawn_points(text: &str) -> Result<Vec<([f32; 3], f32)>, String> {
    text.split(';')
        .filter(|point| !point.trim().is_empty())
        .map(|point| {
            let numbers: Vec<f32> = point
                .split(',')
                .map(|number| number.trim().parse::<f32>())
                .collect::<Result<_, _>>()
                .map_err(|_| format!("not numbers: {point}"))?;
            match numbers[..] {
                [x, y, z, heading] => Ok(([x, y, z], heading)),
                _ => Err(format!("not x,y,z,heading: {point}")),
            }
        })
        .collect()
}

/// `weapon:ammunition,...`, or what's wrong with it.
fn loadout(text: &str) -> Result<Vec<(u8, u16)>, String> {
    text.split(',')
        .filter(|entry| !entry.trim().is_empty())
        .map(|entry| {
            let (weapon, ammunition) = entry
                .split_once(':')
                .ok_or_else(|| format!("not weapon:ammunition: {entry}"))?;
            match (
                weapon.trim().parse::<u8>(),
                ammunition.trim().parse::<u16>(),
            ) {
                (Ok(weapon), Ok(ammunition)) if weapon <= sao_core::proto::MAX_WEAPON => {
                    Ok((weapon, ammunition))
                }
                _ => Err(format!("not a weapon and its ammunition: {entry}")),
            }
        })
        .collect()
}

fn main() -> ExitCode {
    let address = std::env::args()
        .nth(1)
        .unwrap_or_else(|| DEFAULT_ADDRESS.to_string());
    let mut config = Config::default();
    for (name, set) in [
        (
            "SAO_SPAWN",
            (|config: &mut Config, text: &str| {
                spawn_points(text).map(|points| config.spawn_points = points)
            }) as fn(&mut Config, &str) -> Result<(), String>,
        ),
        ("SAO_LOADOUT", |config: &mut Config, text: &str| {
            loadout(text).map(|weapons| {
                config.loadout = weapons;
                config.loadout.truncate(sao_core::proto::MAX_LOADOUT);
            })
        }),
        ("SAO_TIME", |config: &mut Config, text: &str| {
            let parts: Vec<&str> = text.trim().split(':').collect();
            match (
                parts.first().and_then(|hour| hour.parse::<u8>().ok()),
                parts.get(1).and_then(|minute| minute.parse::<u8>().ok()),
            ) {
                (Some(hour), Some(minute)) if parts.len() == 2 && hour < 24 && minute < 60 => {
                    config.clock_start = (hour, minute);
                    Ok(())
                }
                _ => Err(format!("{text:?} isn't a time, as 22:30")),
            }
        }),
        ("SAO_WEATHER", |config: &mut Config, text: &str| {
            let weathers: Result<Vec<u8>, _> = text
                .split(',')
                .map(|weather| weather.trim().parse::<u8>())
                .collect();
            match weathers {
                Ok(weathers)
                    if !weathers.is_empty()
                        && weathers
                            .iter()
                            .all(|&weather| weather <= sao_core::proto::MAX_WEATHER) =>
                {
                    config.weathers = weathers;
                    Ok(())
                }
                _ => Err(format!(
                    "{text:?} isn't a list of weathers, as 1,8 (0 to 22)"
                )),
            }
        }),
        (
            "SAO_WEATHER_SECONDS",
            |config: &mut Config, text: &str| match text.trim().parse::<u64>() {
                Ok(seconds) if seconds > 0 => {
                    config.weather_length = std::time::Duration::from_secs(seconds);
                    Ok(())
                }
                _ => Err(format!("{text:?} isn't a number of seconds")),
            },
        ),
        ("SAO_COMMANDS", |config: &mut Config, text: &str| {
            config.commands = text.trim() != "0";
            Ok(())
        }),
        ("SAO_DRIVER_LOCKS", |config: &mut Config, text: &str| {
            config.driver_locks = text.trim() != "0";
            Ok(())
        }),
        ("SAO_ARMOUR", |config: &mut Config, text: &str| {
            match text.trim().parse::<u8>() {
                Ok(armour) if armour <= sao_core::proto::FULL_ARMOUR => {
                    config.armour = armour;
                    Ok(())
                }
                _ => Err(format!("{text:?} isn't an armour, 0 to 100")),
            }
        }),
    ] {
        if let Ok(text) = std::env::var(name) {
            if let Err(error) = set(&mut config, &text) {
                eprintln!("server: ${name}: {error}");
                return ExitCode::FAILURE;
            }
        }
    }
    println!(
        "server: {} spawn points, {} weapons given",
        config.spawn_points.len(),
        config.loadout.len()
    );
    let capacity = config.max_players as u32;
    let mut server = match Server::bind(&address, config) {
        Ok(server) => server,
        Err(error) => {
            eprintln!("server: can't bind {address}: {error}");
            return ExitCode::FAILURE;
        }
    };
    server.verbose = true;
    // the gamemode: its entry file, run beside the server (src/gamemode.rs); `$SAO_GAMEMODE_WATCH=1` starts it
    // again whenever one of its files changes
    if let Ok(entry) = std::env::var("SAO_GAMEMODE") {
        let watch = std::env::var("SAO_GAMEMODE_WATCH").is_ok_and(|watch| watch == "1");
        if let Err(error) = server.attach_gamemode(&entry, watch) {
            eprintln!("server: can't start the gamemode {entry}: {error}");
            return ExitCode::FAILURE;
        }
        println!("server: gamemode {entry}");
    }
    println!(
        "server: listening on {address} (udp), protocol {}",
        sao_core::proto::PROTOCOL_VERSION
    );

    // the directory of games this server says it is there to, if any (src/announce.rs)
    let players = Arc::new(AtomicU32::new(0));
    let port = server.local_addr().map_or(0, |address| address.port());
    match announce::Announce::from_environment(port, capacity) {
        Ok(Some(announce)) => announce.start(players.clone()),
        Ok(None) => {}
        Err(error) => {
            eprintln!("server: {error}");
            return ExitCode::FAILURE;
        }
    }

    let stop = AtomicBool::new(false);
    let mut last_report = Instant::now();
    let mut before = server.stats.clone();
    loop {
        server.step();
        players.store(
            server.player_count() as u32,
            std::sync::atomic::Ordering::Relaxed,
        );
        if stop.load(std::sync::atomic::Ordering::Relaxed) {
            break;
        }
        let elapsed = last_report.elapsed();
        if elapsed >= REPORT_EVERY {
            let stats = server.stats.clone();
            if server.player_count() > 0 {
                let ticks = (stats.ticks - before.ticks).max(1);
                let seconds = elapsed.as_secs_f64();
                println!(
                    "server: {} players; tick {:.2} ms mean, {:.2} ms longest ever; in {:.0} kB/s, out {:.0} kB/s; \
                     refused {} datagrams, {} violations",
                    server.player_count(),
                    (stats.tick_total - before.tick_total).as_secs_f64() * 1000.0 / ticks as f64,
                    stats.tick_max.as_secs_f64() * 1000.0,
                    (stats.bytes_in - before.bytes_in) as f64 / 1000.0 / seconds,
                    (stats.bytes_out - before.bytes_out) as f64 / 1000.0 / seconds,
                    stats.replayed + stats.forged + stats.malformed + stats.unknown_connection + stats.handshakes_ignored,
                    stats.violations(),
                );
            }
            before = stats;
            last_report = Instant::now();
        }
    }
    ExitCode::SUCCESS
}
