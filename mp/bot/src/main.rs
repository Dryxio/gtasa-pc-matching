//! Clients with no game: `sao-bot <address> <count> <seconds> [radius] [x y z]`. Each walks a circle of its own
//! inside a disc of `radius` units (300 by default; a small radius puts everybody in one place, which is the hard
//! case) around `x y z` (the map's centre by default), and the program prints what they receive once a second.

use std::f32::consts::TAU;
use std::process::ExitCode;
use std::thread::sleep;
use std::time::{Duration, Instant};

use sao_core::client::{Client, Status};
use sao_core::proto::{PlayerState, MOVE_AMOUNT_FULL, TICK_RATE};

struct Bot {
    client: Client,
    centre: [f32; 2],
    phase: f32,
}

const WALK_RADIUS: f32 = 10.0;
/// units a second: a run
const WALK_SPEED: f32 = 6.0;

fn main() -> ExitCode {
    let arguments: Vec<String> = std::env::args().collect();
    let (Some(address), Some(count), Some(seconds)) = (
        arguments.get(1),
        arguments.get(2).and_then(|text| text.parse::<usize>().ok()),
        arguments.get(3).and_then(|text| text.parse::<u64>().ok()),
    ) else {
        eprintln!("usage: sao-bot <address> <count> <seconds> [radius] [x y z]");
        return ExitCode::FAILURE;
    };
    let number = |index: usize, default: f32| {
        arguments
            .get(index)
            .and_then(|text| text.parse::<f32>().ok())
            .unwrap_or(default)
    };
    let radius = number(4, 300.0);
    let middle = [number(5, 0.0), number(6, 0.0), number(7, 13.0)];

    let mut bots = Vec::with_capacity(count);
    for index in 0..count {
        let client = match Client::connect(address, &format!("bot{index}")) {
            Ok(client) => client,
            Err(error) => {
                eprintln!("bot: can't open a socket to {address}: {error}");
                return ExitCode::FAILURE;
            }
        };
        // spread over the disc on a spiral, the same every run
        let fraction = (index as f32 + 0.5) / count as f32;
        let (distance, angle) = (radius * fraction.sqrt(), index as f32 * 2.399_963);
        let centre = [
            middle[0] + distance * angle.cos(),
            middle[1] + distance * angle.sin(),
        ];
        bots.push(Bot {
            client,
            centre,
            phase: angle,
        });
    }

    let started = Instant::now();
    let interval = Duration::from_secs(1) / TICK_RATE;
    let mut next_report = started + Duration::from_secs(1);
    let (mut last_received, mut last_bytes) = (0u64, 0u64);
    while started.elapsed() < Duration::from_secs(seconds) {
        let frame = Instant::now();
        let time = started.elapsed().as_secs_f32();
        for bot in bots.iter_mut() {
            let angle = bot.phase + time * WALK_SPEED / WALK_RADIUS;
            bot.client.set_state(PlayerState {
                position: [
                    bot.centre[0] + WALK_RADIUS * angle.cos(),
                    bot.centre[1] + WALK_RADIUS * angle.sin(),
                    middle[2],
                ],
                velocity: [-WALK_SPEED * angle.sin(), WALK_SPEED * angle.cos(), 0.0],
                heading: (angle + TAU / 4.0) % TAU,
                // what a game sends for a player running that circle: the stick full, steering along it
                move_heading: (angle + TAU / 4.0) % TAU,
                flags: 0,
                move_amount: MOVE_AMOUNT_FULL,
                ..Default::default()
            });
            bot.client.update();
        }
        if frame >= next_report {
            next_report += Duration::from_secs(1);
            let connected = bots
                .iter()
                .filter(|bot| bot.client.status() == Status::Connected)
                .count();
            let failed = bots
                .iter()
                .filter(|bot| {
                    !matches!(bot.client.status(), Status::Connected | Status::Connecting)
                })
                .count();
            let known: usize = bots.iter().map(|bot| bot.client.remote_count()).sum();
            let with_sample: usize = bots
                .iter()
                .map(|bot| {
                    bot.client
                        .remotes()
                        .filter(|remote| remote.sample.is_some())
                        .count()
                })
                .sum();
            let received: u64 = bots
                .iter()
                .map(|bot| bot.client.stats.snapshots_received)
                .sum();
            let bytes: u64 = bots.iter().map(|bot| bot.client.stats.bytes_received).sum();
            let round_trips: Vec<f32> = bots
                .iter()
                .filter_map(|bot| bot.client.round_trip_ms())
                .collect();
            let per_bot = connected.max(1) as f64;
            println!(
                "bot: {connected}/{count} connected, {failed} failed; each knows {:.1} players, has a position for {:.1}; \
                 {:.1} snapshots/s and {:.1} kB/s each; round trip {:.1} ms",
                known as f64 / per_bot,
                with_sample as f64 / per_bot,
                (received - last_received) as f64 / per_bot,
                (bytes - last_bytes) as f64 / 1000.0 / per_bot,
                round_trips.iter().sum::<f32>() / round_trips.len().max(1) as f32,
            );
            (last_received, last_bytes) = (received, bytes);
        }
        if let Some(rest) = interval.checked_sub(frame.elapsed()) {
            sleep(rest);
        }
    }
    let connected = bots
        .iter()
        .filter(|bot| bot.client.status() == Status::Connected)
        .count();
    if connected == count {
        ExitCode::SUCCESS
    } else {
        eprintln!("bot: only {connected} of {count} were connected at the end");
        ExitCode::FAILURE
    }
}
