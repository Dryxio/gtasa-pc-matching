//! The gamemode's host against the real thing: the server runs mp/gamemodes/freeroam with Node, and clients of
//! the core's give it commands. Skipped (it says so) on a machine with no Node.

use std::net::SocketAddr;
use std::process::Command;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::thread::{sleep, spawn, JoinHandle};
use std::time::{Duration, Instant};

use sao_core::client::Client;
use sao_core::proto::{action, PlayerState};
use sao_server::{gamemode, Config, Server, Stats};

fn has_node() -> bool {
    let found = Command::new("node").arg("--version").output().is_ok();
    if !found {
        eprintln!("no Node on this machine: the gamemode's test is skipped");
    }
    found
}

struct Running {
    address: SocketAddr,
    stop: Arc<AtomicBool>,
    thread: JoinHandle<Stats>,
}

/// A server with a gamemode attached (and room for a test's many lines of chat).
fn start(entry: &str) -> Running {
    let mut server = Server::bind(
        "127.0.0.1:0",
        Config {
            chat_lines: 100,
            ..Config::default()
        },
    )
    .unwrap();
    server
        .attach_gamemode(
            &format!("{}/../gamemodes/{entry}", env!("CARGO_MANIFEST_DIR")),
            false,
        )
        .unwrap();
    let address = server.local_addr().unwrap();
    let stop = Arc::new(AtomicBool::new(false));
    let flag = stop.clone();
    let thread = spawn(move || {
        server.run(&flag);
        server.stats
    });
    Running {
        address,
        stop,
        thread,
    }
}

fn pump(
    clients: &mut [&mut Client],
    limit: Duration,
    mut done: impl FnMut(&mut [&mut Client]) -> bool,
) -> bool {
    let started = Instant::now();
    while started.elapsed() < limit {
        for client in clients.iter_mut() {
            client.update();
            client.set_state(PlayerState {
                position: [2495.0, -1668.0, 13.4],
                ..Default::default()
            });
        }
        if done(clients) {
            return true;
        }
        sleep(Duration::from_millis(10));
    }
    false
}

/// Gives a command and waits for the lines it's answered with (the server's voice: nobody's).
fn ask(clients: &mut [&mut Client], line: &str, answers: usize) -> Vec<String> {
    clients[0].chat(line);
    let mut heard = Vec::new();
    pump(clients, Duration::from_secs(5), |clients| {
        while let Some((speaker, text)) = clients[0].poll_chat() {
            assert_eq!(speaker, 0);
            heard.push(text);
        }
        heard.len() >= answers
    });
    heard
}

#[test]
fn the_schema_names_what_the_server_does() {
    let schema: serde_json::Value =
        serde_json::from_str(include_str!("../../schema/api.json")).unwrap();
    let names = |of: &str| -> Vec<String> {
        let mut names: Vec<String> = schema[of].as_object().unwrap().keys().cloned().collect();
        names.sort();
        names
    };
    let sorted = |list: &[&str]| -> Vec<String> {
        let mut names: Vec<String> = list.iter().map(|name| name.to_string()).collect();
        names.sort();
        names
    };
    assert_eq!(names("calls"), sorted(&gamemode::CALLS));
    assert_eq!(names("events"), sorted(&gamemode::EVENTS));
}

#[test]
fn freeroam_answers_its_players() {
    if !has_node() {
        return;
    }
    let server = start("freeroam/main.ts");
    let mut a = Client::connect(&server.address.to_string(), "Ann").unwrap();
    let mut b = Client::connect(&server.address.to_string(), "Bob").unwrap();
    assert!(pump(
        &mut [&mut a, &mut b],
        Duration::from_secs(5),
        |clients| { clients.iter().all(|client| client.player_id().is_some()) }
    ));
    // what the gamemode says when a player joins may come first: it is a line of the server's too
    let mut clients = [&mut a, &mut b];
    // where a player is reaches the gamemode ten times a second
    pump(&mut clients, Duration::from_millis(600), |_| false);
    let welcome = ask(&mut clients, "/pos", 2);
    assert!(
        welcome.iter().any(|line| line.starts_with("Freeroam")),
        "{welcome:?}"
    );
    assert!(
        welcome
            .iter()
            .any(|line| line.starts_with("2495.0 -1668.0")),
        "{welcome:?}"
    );

    assert_eq!(
        ask(&mut clients, "/weapon 31 200", 1),
        ["weapon 31, 200 rounds"]
    );
    // a refusal of the server's comes back to the gamemode as an error, which it says
    let refused = ask(&mut clients, "/weapon 99", 1);
    assert!(
        refused[0].contains("isn't a weapon the server knows"),
        "{refused:?}"
    );
    assert_eq!(
        ask(&mut clients, "/nothing", 1),
        ["no command /nothing (see /help)"]
    );
    assert_eq!(ask(&mut clients, "/time 22:30", 1), ["22:30"]);
    assert_eq!(ask(&mut clients, "/dance2", 1), ["dance2"]);
    pump(&mut clients, Duration::from_millis(500), |_| false);
    assert_eq!(clients[0].own_pose().action, action::DANCE_2);
    // asked again, it ends: the gamemode knows what the player is at from the server
    assert_eq!(ask(&mut clients, "/dance2", 1), ["none"]);
    assert_eq!(ask(&mut clients, "/tp bob", 1), ["at Bob"]);
    drop(clients);
    assert_eq!(
        b.take_world().map(|(hour, minute, _)| (hour, minute)),
        Some((22, 30))
    );
    // nobody else saw a command or its answer, but for the gamemode's welcome
    let mut others = Vec::new();
    while let Some((_, text)) = b.poll_chat() {
        others.push(text);
    }
    assert_eq!(others, ["Freeroam. /help lists the commands."]);

    server.stop.store(true, Ordering::Relaxed);
    let stats = server.thread.join().unwrap();
    assert_eq!(stats.violations(), 0);
}
