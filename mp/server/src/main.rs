//! The dedicated server's program: `sao-server [address]`, by default 0.0.0.0:7777.

use std::process::ExitCode;
use std::sync::atomic::AtomicBool;
use std::time::{Duration, Instant};

use sao_server::{Config, Server};

const DEFAULT_ADDRESS: &str = "0.0.0.0:7777";
const REPORT_EVERY: Duration = Duration::from_secs(5);

fn main() -> ExitCode {
    let address = std::env::args()
        .nth(1)
        .unwrap_or_else(|| DEFAULT_ADDRESS.to_string());
    let mut server = match Server::bind(&address, Config::default()) {
        Ok(server) => server,
        Err(error) => {
            eprintln!("server: can't bind {address}: {error}");
            return ExitCode::FAILURE;
        }
    };
    server.verbose = true;
    println!(
        "server: listening on {address} (udp), protocol {}",
        sao_core::proto::PROTOCOL_VERSION
    );

    let stop = AtomicBool::new(false);
    let mut last_report = Instant::now();
    let mut before = server.stats.clone();
    loop {
        server.step();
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
