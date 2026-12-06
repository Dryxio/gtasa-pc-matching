//! The multiplayer's dedicated server.
//!
//! Phase 0: it binds a UDP port and answers the client module's probe datagram, which only shows both sides build,
//! start and reach each other. The probe is plain text and isn't the protocol (mp/README.md).

use std::collections::HashSet;
use std::net::{SocketAddr, UdpSocket};
use std::process::ExitCode;

const PROBE: &[u8] = b"SAO0 probe";
const PROBE_ANSWER: &[u8] = b"SAO0 probe-ack";
const DEFAULT_ADDRESS: &str = "0.0.0.0:7777";

fn main() -> ExitCode {
    let address = std::env::args().nth(1).unwrap_or_else(|| DEFAULT_ADDRESS.to_string());
    let socket = match UdpSocket::bind(&address) {
        Ok(socket) => socket,
        Err(error) => {
            eprintln!("server: can't bind {address}: {error}");
            return ExitCode::FAILURE;
        }
    };
    println!("server: listening on {address} (udp)");

    let mut seen: HashSet<SocketAddr> = HashSet::new();
    let mut buffer = [0u8; 1500];
    loop {
        let (length, from) = match socket.recv_from(&mut buffer) {
            Ok(received) => received,
            Err(error) => {
                eprintln!("server: receive failed: {error}");
                continue;
            }
        };
        if &buffer[..length] != PROBE {
            continue;
        }
        if seen.insert(from) {
            println!("server: first probe from {from}");
        }
        if let Err(error) = socket.send_to(PROBE_ANSWER, from) {
            eprintln!("server: answer to {from} failed: {error}");
        }
    }
}
