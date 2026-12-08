//! The server and real clients over the loopback: what honest clients get, and what hostile ones don't
//! (mp/docs/security.md).

use std::net::{SocketAddr, UdpSocket};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::thread::{sleep, spawn, JoinHandle};
use std::time::{Duration, Instant};

use sao_core::client::{Client, PlayerEvent, RemoteVehicle, Status, VehicleEvent};
use sao_core::conn::Connection;
use sao_core::crypto::{derive_session_keys, Cipher, Direction, KeyPair};
use sao_core::handshake;
use sao_core::proto::{
    packet, reject, state_flags, vehicle_flags, Message, PlayerState, VehicleState, MAX_DATAGRAM,
};
use sao_server::{Config, Server, Stats};

struct Running {
    address: SocketAddr,
    stop: Arc<AtomicBool>,
    thread: JoinHandle<Stats>,
}

impl Running {
    fn start(config: Config) -> Self {
        let mut server = Server::bind("127.0.0.1:0", config).unwrap();
        let address = server.local_addr().unwrap();
        let stop = Arc::new(AtomicBool::new(false));
        let flag = stop.clone();
        let thread = spawn(move || {
            server.run(&flag);
            server.stats
        });
        Self {
            address,
            stop,
            thread,
        }
    }

    fn client(&self, name: &str) -> Client {
        Client::connect(&self.address.to_string(), name).unwrap()
    }

    fn stop(self) -> Stats {
        self.stop.store(true, Ordering::Relaxed);
        self.thread.join().unwrap()
    }
}

fn at(x: f32, y: f32) -> PlayerState {
    PlayerState {
        position: [x, y, 13.0],
        ..Default::default()
    }
}

/// Updates the clients at 100 a second until `done` holds or `limit` passes; says whether it held.
fn pump(
    clients: &mut [&mut Client],
    limit: Duration,
    mut done: impl FnMut(&[&mut Client]) -> bool,
) -> bool {
    let started = Instant::now();
    while started.elapsed() < limit {
        for client in clients.iter_mut() {
            client.update();
        }
        if done(clients) {
            return true;
        }
        sleep(Duration::from_millis(10));
    }
    false
}

fn position_of(client: &Client, name: &str) -> Option<[f32; 3]> {
    client
        .remotes()
        .find(|remote| remote.name == name)
        .and_then(|remote| remote.sample)
        .map(|(state, _)| state.position)
}

#[test]
fn three_clients_see_each_other() {
    let server = Running::start(Config::default());
    let (mut a, mut b, mut c) = (server.client("a"), server.client("b"), server.client("c"));
    a.set_state(at(10.0, 0.0));
    b.set_state(at(20.0, 0.0));
    c.set_state(at(30.0, 0.0));
    let seen = pump(
        &mut [&mut a, &mut b, &mut c],
        Duration::from_secs(5),
        |clients| {
            clients.iter().all(|client| {
                client.status() == Status::Connected
                    && client.remote_count() == 2
                    && client.remotes().all(|remote| remote.sample.is_some())
            })
        },
    );
    assert!(seen, "every client has a position for the two others");
    assert_eq!(position_of(&a, "b"), Some([20.0, 0.0, 13.0]));
    assert_eq!(position_of(&a, "c"), Some([30.0, 0.0, 13.0]));
    assert_eq!(position_of(&c, "a"), Some([10.0, 0.0, 13.0]));
    let ids: Vec<Option<u16>> = vec![a.player_id(), b.player_id(), c.player_id()];
    assert!(
        ids.iter().all(Option::is_some) && ids[0] != ids[1] && ids[1] != ids[2] && ids[0] != ids[2]
    );
    assert!(a.round_trip_ms().is_some() && a.server_time_ms().is_some());
    let stats = server.stop();
    assert_eq!(stats.connections_accepted, 3);
    assert_eq!(stats.violations(), 0);
}

#[test]
fn a_client_that_goes_silent_is_announced_as_gone() {
    let server = Running::start(Config {
        timeout: Duration::from_millis(300),
        ..Config::default()
    });
    let (mut a, mut b) = (server.client("a"), server.client("b"));
    assert!(pump(
        &mut [&mut a, &mut b],
        Duration::from_secs(5),
        |clients| clients[0].remote_count() == 1
    ));
    drop(b);
    assert!(pump(
        &mut [&mut a],
        Duration::from_secs(5),
        |clients| clients[0].remote_count() == 0
    ));
    server.stop();
}

#[test]
fn a_teleport_is_refused_and_a_run_is_not() {
    let server = Running::start(Config::default());
    let (mut cheat, mut watcher) = (server.client("cheat"), server.client("watcher"));
    cheat.set_state(at(0.0, 0.0));
    watcher.set_state(at(5.0, 0.0));
    assert!(pump(
        &mut [&mut cheat, &mut watcher],
        Duration::from_secs(5),
        |clients| { position_of(clients[1], "cheat") == Some([0.0, 0.0, 13.0]) }
    ));

    // a run: 6 units a second for half a second
    for step in 1..=15 {
        cheat.set_state(at(step as f32 * 0.2, 0.0));
        pump(
            &mut [&mut cheat, &mut watcher],
            Duration::from_millis(33),
            |_| false,
        );
    }
    assert!(
        pump(
            &mut [&mut cheat, &mut watcher],
            Duration::from_secs(5),
            |clients| { position_of(clients[1], "cheat") == Some([3.0, 0.0, 13.0]) }
        ),
        "an honest run reaches the watcher"
    );

    // a teleport across the map, then holding there
    cheat.set_state(at(2000.0, 2000.0));
    pump(
        &mut [&mut cheat, &mut watcher],
        Duration::from_millis(500),
        |_| false,
    );
    assert_eq!(
        position_of(&watcher, "cheat"),
        Some([3.0, 0.0, 13.0]),
        "the watcher never sees the teleport"
    );

    // numbers that aren't numbers, and a place outside the world
    cheat.set_state(PlayerState {
        position: [f32::NAN, 0.0, 13.0],
        ..Default::default()
    });
    pump(
        &mut [&mut cheat, &mut watcher],
        Duration::from_millis(200),
        |_| false,
    );
    cheat.set_state(at(1.0e9, 0.0));
    pump(
        &mut [&mut cheat, &mut watcher],
        Duration::from_millis(200),
        |_| false,
    );
    assert_eq!(position_of(&watcher, "cheat"), Some([3.0, 0.0, 13.0]));

    // commands no game sends, at a place that would otherwise pass
    cheat.set_state(PlayerState {
        // stood on a vehicle and sat in one
        flags: sao_core::proto::state_flags::SURF | sao_core::proto::state_flags::VEHICLE,
        ..at(3.2, 0.0)
    });
    pump(
        &mut [&mut cheat, &mut watcher],
        Duration::from_millis(200),
        |_| false,
    );
    cheat.set_state(PlayerState {
        move_amount: 4000,
        ..at(3.2, 0.0)
    });
    pump(
        &mut [&mut cheat, &mut watcher],
        Duration::from_millis(200),
        |_| false,
    );
    cheat.set_state(PlayerState {
        move_heading: f32::INFINITY,
        ..at(3.2, 0.0)
    });
    pump(
        &mut [&mut cheat, &mut watcher],
        Duration::from_millis(200),
        |_| false,
    );
    assert_eq!(position_of(&watcher, "cheat"), Some([3.0, 0.0, 13.0]));

    let stats = server.stop();
    assert!(
        stats.bad_commands >= 2,
        "the commands no game sends were counted"
    );
    assert!(stats.too_fast > 0, "the teleport was counted");
    assert!(stats.not_finite > 0, "the NaN was counted");
    assert!(
        stats.out_of_world > 0,
        "the place outside the world was counted"
    );
}

fn vehicle_at(x: f32, y: f32) -> VehicleState {
    VehicleState {
        position: [x, y, 13.0],
        rotation: [0.0, 0.0, 0.6, 0.8],
        ..Default::default()
    }
}

fn sat_in(vehicle_id: u32, seat: u8, x: f32, y: f32) -> PlayerState {
    PlayerState {
        flags: state_flags::VEHICLE,
        vehicle_id,
        seat,
        ..at(x, y)
    }
}

/// Pumps until the client has a vehicle event, and returns it.
fn next_event(clients: &mut [&mut Client], of: usize) -> VehicleEvent {
    let mut event = None;
    let started = Instant::now();
    while event.is_none() && started.elapsed() < Duration::from_secs(5) {
        for client in clients.iter_mut() {
            client.update();
        }
        event = clients[of].poll_event();
        sleep(Duration::from_millis(10));
    }
    event.expect("a vehicle event")
}

/// Two players near each other, and a vehicle the first has registered: (server, driver, watcher, vehicle's id).
fn with_a_vehicle(config: Config) -> (Running, Client, Client, u32) {
    let server = Running::start(config);
    let (mut driver, mut watcher) = (server.client("driver"), server.client("watcher"));
    driver.set_state(at(10.0, 10.0));
    watcher.set_state(at(12.0, 10.0));
    assert!(pump(
        &mut [&mut driver, &mut watcher],
        Duration::from_secs(5),
        |clients| {
            position_of(clients[1], "driver").is_some()
                && position_of(clients[0], "watcher").is_some()
        }
    ));
    driver.register_vehicle(77, 411, vehicle_at(11.0, 10.0));
    let vehicle_id = loop {
        if let VehicleEvent::Registered {
            token: 77,
            vehicle_id,
        } = next_event(&mut [&mut driver, &mut watcher], 0)
        {
            break vehicle_id;
        }
    };
    assert!(driver.owns_vehicle(vehicle_id));
    (server, driver, watcher, vehicle_id)
}

fn seen_vehicle(client: &Client, vehicle_id: u32) -> Option<RemoteVehicle> {
    client
        .vehicles()
        .find(|vehicle| vehicle.id == vehicle_id)
        .copied()
}

/// Asking twice for the same vehicle, as a game does when the answer is late, names it once.
#[test]
fn a_vehicle_asked_for_twice_is_named_once() {
    let (_server, mut driver, mut watcher, vehicle_id) = with_a_vehicle(Config::default());
    driver.register_vehicle(77, 411, vehicle_at(11.0, 10.0));
    let again = loop {
        if let VehicleEvent::Registered {
            token: 77,
            vehicle_id,
        } = next_event(&mut [&mut driver, &mut watcher], 0)
        {
            break vehicle_id;
        }
    };
    assert_eq!(again, vehicle_id);
}

/// A registered vehicle reaches the others from its owner, and goes to whoever sits at its wheel next.
#[test]
fn a_vehicle_is_the_worlds_and_changes_hands() {
    let (server, mut driver, mut watcher, vehicle_id) = with_a_vehicle(Config::default());
    let driver_id = driver.player_id().unwrap();

    // the driver sits in it and drives it a little
    driver.set_state(sat_in(vehicle_id, 0, 11.0, 10.0));
    driver.set_vehicle(vehicle_id, vehicle_at(11.5, 10.0));
    assert!(pump(
        &mut [&mut driver, &mut watcher],
        Duration::from_secs(5),
        |clients| {
            seen_vehicle(clients[1], vehicle_id).map_or(false, |vehicle| {
                vehicle.model == 411
                    && vehicle.owner == driver_id
                    && vehicle.state == vehicle_at(11.5, 10.0)
            }) && clients[1].remotes().any(|remote| {
                remote.sample.map_or(false, |(state, _)| {
                    state == sat_in(vehicle_id, 0, 11.0, 10.0)
                })
            })
        }
    ));
    assert!(
        seen_vehicle(&driver, vehicle_id).is_none(),
        "a client isn't sent the vehicles it simulates"
    );

    // the watcher can't have the driver's seat, and can have the one beside it
    watcher.set_state(sat_in(vehicle_id, 0, 11.5, 10.0));
    assert_eq!(
        next_event(&mut [&mut driver, &mut watcher], 1),
        VehicleEvent::SeatRefused { vehicle_id }
    );
    watcher.set_state(sat_in(vehicle_id, 1, 11.5, 10.0));
    assert!(pump(
        &mut [&mut driver, &mut watcher],
        Duration::from_secs(5),
        |clients| {
            clients[0]
                .remotes()
                .any(|remote| remote.sample.map_or(false, |(state, _)| state.seat == 1))
        }
    ));

    // the driver gets out; the watcher moves to the wheel, and its game simulates the vehicle from then on
    driver.set_state(at(10.0, 10.0));
    pump(
        &mut [&mut driver, &mut watcher],
        Duration::from_millis(200),
        |_| false,
    );
    assert!(
        driver.owns_vehicle(vehicle_id),
        "an empty vehicle stays its last driver's while it's near"
    );
    watcher.set_state(sat_in(vehicle_id, 0, 11.5, 10.0));
    assert!(pump(
        &mut [&mut driver, &mut watcher],
        Duration::from_secs(5),
        |clients| { clients[1].owns_vehicle(vehicle_id) && !clients[0].owns_vehicle(vehicle_id) }
    ));
    // what the old owner still says of it is no longer believed
    driver.set_vehicle(vehicle_id, vehicle_at(15.0, 10.0));
    watcher.set_vehicle(vehicle_id, vehicle_at(12.0, 10.0));
    assert!(pump(
        &mut [&mut driver, &mut watcher],
        Duration::from_secs(5),
        |clients| {
            seen_vehicle(clients[0], vehicle_id)
                .map_or(false, |vehicle| vehicle.state == vehicle_at(12.0, 10.0))
        }
    ));

    let stats = server.stop();
    assert_eq!(stats.vehicles_registered, 1);
    assert!(stats.seats_refused >= 1);
    assert_eq!(stats.violations(), 0, "nothing here is cheating");
}

/// A vehicle whose owner goes is the nearest player's.
#[test]
fn a_vehicles_damage_is_its_owners_to_say_and_a_wreck_stays_one() {
    let (server, mut driver, mut watcher, vehicle_id) = with_a_vehicle(Config::default());
    driver.set_state(sat_in(vehicle_id, 0, 11.0, 10.0));
    let damaged = VehicleState {
        health: 430,
        doors: 0o400002,
        panels: 0x0300010,
        wheels: 0b01_00,
        lights: 0b01,
        engine: 120,
        ..vehicle_at(11.5, 10.0)
    };
    driver.set_vehicle(vehicle_id, damaged);
    assert!(
        pump(
            &mut [&mut driver, &mut watcher],
            Duration::from_secs(5),
            |clients| seen_vehicle(clients[1], vehicle_id)
                .map_or(false, |vehicle| vehicle.state == damaged)
        ),
        "the watcher has its health and parts"
    );

    // it blows up, and can't be said whole again
    let wreck = VehicleState {
        health: 0,
        flags: vehicle_flags::WRECKED,
        ..damaged
    };
    driver.set_vehicle(vehicle_id, wreck);
    assert!(pump(
        &mut [&mut driver, &mut watcher],
        Duration::from_secs(5),
        |clients| seen_vehicle(clients[1], vehicle_id)
            .map_or(false, |vehicle| vehicle.state == wreck)
    ));
    driver.set_vehicle(vehicle_id, vehicle_at(11.5, 10.0));
    pump(
        &mut [&mut driver, &mut watcher],
        Duration::from_millis(300),
        |_| false,
    );
    assert_eq!(seen_vehicle(&watcher, vehicle_id).unwrap().state, wreck);
    assert!(
        server.stop().bad_vehicle > 0,
        "saying it whole again was counted"
    );
}

#[test]
fn a_vehicle_outlives_its_owner() {
    let (server, driver, mut watcher, vehicle_id) = with_a_vehicle(Config {
        timeout: Duration::from_millis(300),
        ..Config::default()
    });
    drop(driver);
    assert!(pump(
        &mut [&mut watcher],
        Duration::from_secs(5),
        |clients| clients[0].owns_vehicle(vehicle_id)
    ));
    server.stop();
}

/// A vehicle that tows another has it simulated by its own game; what it can't be towing isn't believed.
#[test]
fn a_towed_vehicle_goes_with_the_one_that_tows_it() {
    let (server, mut driver, mut watcher, vehicle_id) = with_a_vehicle(Config::default());
    watcher.register_vehicle(5, 435, vehicle_at(14.0, 10.0));
    let trailer_id = loop {
        if let VehicleEvent::Registered {
            token: 5,
            vehicle_id,
        } = next_event(&mut [&mut driver, &mut watcher], 1)
        {
            break vehicle_id;
        }
    };
    assert!(watcher.owns_vehicle(trailer_id));

    // towing itself, or a vehicle that isn't there: passed on as towing nothing
    driver.set_state(sat_in(vehicle_id, 0, 11.0, 10.0));
    for tow in [vehicle_id, 9999] {
        let state = VehicleState {
            tow,
            spin: tow as u8,
            ..vehicle_at(11.0, 10.0)
        };
        driver.set_vehicle(vehicle_id, state);
        assert!(pump(
            &mut [&mut driver, &mut watcher],
            Duration::from_secs(5),
            |clients| seen_vehicle(clients[1], vehicle_id)
                .map_or(false, |vehicle| vehicle.state.spin == tow as u8)
        ));
        assert_eq!(seen_vehicle(&watcher, vehicle_id).unwrap().state.tow, 0);
        assert!(watcher.owns_vehicle(trailer_id));
    }

    // the trailer behind it: the others see the link, and the trailer is the driver's game's
    driver.set_vehicle(
        vehicle_id,
        VehicleState {
            tow: trailer_id,
            ..vehicle_at(11.0, 10.0)
        },
    );
    assert!(pump(
        &mut [&mut driver, &mut watcher],
        Duration::from_secs(5),
        |clients| {
            clients[0].owns_vehicle(trailer_id)
                && !clients[1].owns_vehicle(trailer_id)
                && seen_vehicle(clients[1], vehicle_id)
                    .map_or(false, |vehicle| vehicle.state.tow == trailer_id)
        }
    ));
    server.stop();
}

/// Vehicles no game has, and vehicles that aren't the sender's.
#[test]
fn a_cheats_vehicles_are_refused() {
    let (server, mut driver, mut cheat, vehicle_id) = with_a_vehicle(Config::default());
    driver.set_vehicle(vehicle_id, vehicle_at(11.0, 10.0));
    pump(
        &mut [&mut driver, &mut cheat],
        Duration::from_millis(200),
        |_| false,
    );

    // a model that isn't a vehicle's, an orientation that isn't one, a vehicle across the map
    cheat.register_vehicle(1, 7, vehicle_at(12.0, 10.0));
    cheat.register_vehicle(
        2,
        411,
        VehicleState {
            rotation: [0.0; 4],
            ..vehicle_at(12.0, 10.0)
        },
    );
    cheat.register_vehicle(3, 411, vehicle_at(2000.0, 2000.0));
    // a seat in a vehicle that doesn't exist, and one in a vehicle too far to reach
    cheat.set_state(sat_in(9999, 0, 12.0, 10.0));
    pump(
        &mut [&mut driver, &mut cheat],
        Duration::from_millis(300),
        |_| false,
    );
    assert_eq!(
        cheat.poll_event(),
        Some(VehicleEvent::SeatRefused { vehicle_id: 9999 })
    );
    assert_eq!(
        position_of(&driver, "watcher"),
        Some([12.0, 10.0, 13.0]),
        "a refused seat's sample isn't passed on"
    );

    // the owner teleports its vehicle
    driver.set_vehicle(vehicle_id, vehicle_at(900.0, 900.0));
    pump(
        &mut [&mut driver, &mut cheat],
        Duration::from_millis(300),
        |_| false,
    );
    assert_eq!(
        seen_vehicle(&cheat, vehicle_id).map(|vehicle| vehicle.state),
        Some(vehicle_at(11.0, 10.0))
    );

    let stats = server.stop();
    assert_eq!(stats.bad_vehicle, 3);
    assert_eq!(stats.vehicles_registered, 1);
    assert!(stats.too_fast > 0, "the vehicle's teleport was counted");
}

/// A raw socket that speaks the handshake by hand, to send what a real client never would.
struct Raw {
    socket: UdpSocket,
    keys: KeyPair,
}

impl Raw {
    fn new(server: SocketAddr) -> Self {
        let socket = UdpSocket::bind("127.0.0.1:0").unwrap();
        socket.connect(server).unwrap();
        socket
            .set_read_timeout(Some(Duration::from_millis(300)))
            .unwrap();
        Self {
            socket,
            keys: KeyPair::generate(),
        }
    }

    fn send(&self, datagram: &[u8]) {
        self.socket.send(datagram).unwrap();
    }

    fn receive(&self) -> Option<Vec<u8>> {
        let mut buffer = [0u8; MAX_DATAGRAM + 1];
        self.socket
            .recv(&mut buffer)
            .ok()
            .map(|length| buffer[..length].to_vec())
    }

    /// drops what's waiting, snapshots included
    fn drain(&self) {
        self.socket.set_nonblocking(true).unwrap();
        let mut buffer = [0u8; MAX_DATAGRAM + 1];
        while self.socket.recv(&mut buffer).is_ok() {}
        self.socket.set_nonblocking(false).unwrap();
    }

    fn cookie(&self) -> handshake::Cookie {
        self.send(&handshake::build_hello(&self.keys.public));
        handshake::parse_cookie(&self.receive().expect("a cookie")).expect("a cookie")
    }

    /// the whole handshake, by hand
    fn connect(&self, name: &str) -> Connection {
        let cookie = self.cookie();
        let keys = derive_session_keys(
            &self.keys,
            &cookie.server_public,
            &self.keys.public,
            &cookie.server_public,
        )
        .unwrap();
        let cipher = Cipher::new(&keys, Direction::ClientToServer);
        self.send(&handshake::build_connect(
            &self.keys.public,
            cookie.time,
            &cookie.cookie,
            &cipher,
            name,
            None,
        ));
        let id = handshake::parse_accept(&self.receive().expect("an accept"), &cipher)
            .expect("an accept");
        Connection::new(id, &keys, Direction::ClientToServer, Instant::now())
    }
}

#[test]
fn an_identity_is_one_player_and_cannot_be_claimed() {
    let server = Running::start(Config::default());
    let address = server.address.to_string();
    let mut a = Client::connect_as(&address, "a", Some(KeyPair::from_secret([5; 32]))).unwrap();
    let mut b = server.client("b");
    a.set_state(at(10.0, 0.0));
    b.set_state(at(20.0, 0.0));
    let met = pump(&mut [&mut a, &mut b], Duration::from_secs(5), |clients| {
        clients.iter().all(|client| client.remote_count() == 1)
    });
    assert!(met, "the two see each other");

    // the same identity comes in again: it takes the place of the one that was here
    let mut again =
        Client::connect_as(&address, "a again", Some(KeyPair::from_secret([5; 32]))).unwrap();
    again.set_state(at(10.0, 0.0));
    let replaced = pump(
        &mut [&mut again, &mut b],
        Duration::from_secs(5),
        |clients| {
            clients[0].status() == Status::Connected
                && clients[1].remote_count() == 1
                && clients[1].remotes().all(|remote| remote.name == "a again")
        },
    );
    assert!(replaced, "one player for the identity, the last to come");

    // somebody else's identity, without its key: nobody
    let raw = Raw::new(server.address);
    let cookie = raw.cookie();
    let keys = derive_session_keys(
        &raw.keys,
        &cookie.server_public,
        &raw.keys.public,
        &cookie.server_public,
    )
    .unwrap();
    let cipher = Cipher::new(&keys, Direction::ClientToServer);
    raw.send(&handshake::build_connect(
        &raw.keys.public,
        cookie.time,
        &cookie.cookie,
        &cipher,
        "thief",
        Some(&handshake::Identity {
            public: KeyPair::from_secret([5; 32]).public,
            proof: [9; 32],
        }),
    ));
    assert_eq!(
        raw.receive(),
        None,
        "an identity that isn't proven opens nothing"
    );
    let stats = server.stop();
    assert_eq!(stats.connections_accepted, 3);
}

#[test]
fn hostile_datagrams_get_nothing() {
    let server = Running::start(Config::default());
    let raw = Raw::new(server.address);

    // junk, an empty datagram, a short hello: no answer at all
    raw.send(&[0xff; 40]);
    raw.send(&[]);
    raw.send(&handshake::build_hello(&raw.keys.public)[..200]);
    assert_eq!(raw.receive(), None, "nothing is answered");

    // another protocol version is told so
    let mut old = handshake::build_hello(&raw.keys.public);
    old[1] = 99;
    raw.send(&old);
    assert_eq!(
        handshake::parse_reject(&raw.receive().unwrap()),
        Some(reject::VERSION)
    );

    // a cookie is good only from the address it was made for
    let cookie = raw.cookie();
    let keys = derive_session_keys(
        &raw.keys,
        &cookie.server_public,
        &raw.keys.public,
        &cookie.server_public,
    )
    .unwrap();
    let cipher = Cipher::new(&keys, Direction::ClientToServer);
    let connect = handshake::build_connect(
        &raw.keys.public,
        cookie.time,
        &cookie.cookie,
        &cipher,
        "thief",
        None,
    );
    let elsewhere = Raw::new(server.address);
    elsewhere.send(&connect);
    assert_eq!(elsewhere.receive(), None, "a stolen cookie opens nothing");

    // a made-up cookie
    raw.send(&handshake::build_connect(
        &raw.keys.public,
        cookie.time,
        &[7; 32],
        &cipher,
        "forger",
        None,
    ));
    assert_eq!(raw.receive(), None);

    // data for a connection that doesn't exist
    let mut data = vec![packet::DATA];
    data.extend_from_slice(&[1; 60]);
    raw.send(&data);
    assert_eq!(raw.receive(), None);

    let stats = server.stop();
    assert_eq!(stats.connections_accepted, 0);
    assert!(stats.handshakes_ignored >= 5);
    assert_eq!(stats.unknown_connection, 1);
}

#[test]
fn replayed_and_changed_datagrams_are_dropped() {
    let server = Running::start(Config::default());
    let raw = Raw::new(server.address);
    let mut connection = raw.connect("raw");
    let datagram =
        connection.build_datagram(Instant::now(), 1, |_| vec![Message::State(at(1.0, 1.0))]);
    raw.send(&datagram);
    raw.send(&datagram);
    raw.send(&datagram);
    let mut changed =
        connection.build_datagram(Instant::now(), 2, |_| vec![Message::State(at(1.0, 1.0))]);
    let last = changed.len() - 1;
    changed[last] ^= 0x40;
    raw.send(&changed);
    // a message only the server sends
    raw.send(&connection.build_datagram(Instant::now(), 3, |_| vec![Message::Snapshot(vec![])]));
    sleep(Duration::from_millis(200));
    let stats = server.stop();
    assert_eq!(stats.connections_accepted, 1);
    assert_eq!(stats.replayed, 2);
    assert_eq!(stats.forged, 1);
    assert_eq!(stats.not_a_client_message, 1);
}

#[test]
fn a_full_server_says_so_and_asking_twice_makes_one_player() {
    let server = Running::start(Config {
        max_players: 1,
        ..Config::default()
    });
    let first = Raw::new(server.address);
    let cookie = first.cookie();
    let keys = derive_session_keys(
        &first.keys,
        &cookie.server_public,
        &first.keys.public,
        &cookie.server_public,
    )
    .unwrap();
    let cipher = Cipher::new(&keys, Direction::ClientToServer);
    let connect = handshake::build_connect(
        &first.keys.public,
        cookie.time,
        &cookie.cookie,
        &cipher,
        "one",
        None,
    );
    first.send(&connect);
    let id = handshake::parse_accept(&first.receive().unwrap(), &cipher).unwrap();
    // the accept was "lost": the same connect again gives the same connection
    first.drain();
    first.send(&connect);
    let again = loop {
        let datagram = first.receive().expect("a second accept");
        if let Some(id) = handshake::parse_accept(&datagram, &cipher) {
            break id;
        }
    };
    assert_eq!(again, id);

    let mut second = server.client("two");
    assert!(pump(
        &mut [&mut second],
        Duration::from_secs(5),
        |clients| clients[0].status() != Status::Connecting
    ));
    assert_eq!(second.status(), Status::Rejected(reject::FULL));
    let stats = server.stop();
    assert_eq!(stats.connections_accepted, 1);
}

#[test]
fn a_flood_of_states_is_cut_at_the_limit() {
    let server = Running::start(Config::default());
    let raw = Raw::new(server.address);
    let mut connection = raw.connect("flood");
    for index in 0..500u32 {
        raw.send(&connection.build_datagram(Instant::now(), index + 1, |_| {
            vec![Message::State(at(0.0, 0.0))]
        }));
    }
    sleep(Duration::from_millis(300));
    let stats = server.stop();
    assert!(
        stats.too_many_messages >= 400,
        "{} were refused",
        stats.too_many_messages
    );
}

/// Updates the clients until the client `of` is told something about players' lives.
fn next_player_event(clients: &mut [&mut Client], of: usize) -> PlayerEvent {
    let mut event = None;
    let started = Instant::now();
    while event.is_none() && started.elapsed() < Duration::from_secs(5) {
        for client in clients.iter_mut() {
            client.update();
        }
        event = clients[of].poll_player_event();
        sleep(Duration::from_millis(10));
    }
    event.expect("the server said something about a player's life")
}

/// A server that puts players at (0, 0) then (10, 0) with a pistol and an M4, respawns them after 300 ms, and two
/// clients put in the world there: the shooter `a` holding the M4 and `b`.
fn with_two_armed(mut config: Config) -> (Running, Client, Client) {
    config.spawn_points = vec![([0.0, 0.0, 13.0], 0.0), ([10.0, 0.0, 13.0], 0.0)];
    if config.loadout.is_empty() {
        config.loadout = vec![(22, 100), (31, 100)];
    }
    let loadout = config.loadout.clone();
    config.respawn_delay = Duration::from_millis(300);
    let server = Running::start(config);
    let (mut a, mut b) = (server.client("a"), server.client("b"));
    // one at a time, so that a is the first put in the world
    a.set_state(at(500.0, 500.0));
    let spawn = next_player_event(&mut [&mut a, &mut b], 0);
    match spawn {
        PlayerEvent::Spawn {
            position,
            health,
            ref weapons,
            ..
        } => {
            assert_eq!(position, [0.0, 0.0, 13.0]);
            assert_eq!(health, 100);
            assert_eq!(weapons, &loadout);
        }
        other => panic!("not put in the world: {other:?}"),
    }
    a.set_state(PlayerState {
        weapon: loadout.last().unwrap().0,
        ..at(0.0, 0.0)
    });
    b.set_state(at(-500.0, 500.0));
    let spawn = next_player_event(&mut [&mut a, &mut b], 1);
    assert!(matches!(spawn, PlayerEvent::Spawn { position, .. } if position == [10.0, 0.0, 13.0]));
    b.set_state(at(10.0, 0.0));
    let seen = pump(&mut [&mut a, &mut b], Duration::from_secs(5), |clients| {
        position_of(clients[0], "b") == Some([10.0, 0.0, 13.0])
            && position_of(clients[1], "a") == Some([0.0, 0.0, 13.0])
    });
    assert!(seen, "each has the other where the server put it");
    (server, a, b)
}

#[test]
fn a_server_with_no_place_for_players_leaves_them_where_they_are() {
    let server = Running::start(Config::default());
    let (mut a, mut b) = (server.client("a"), server.client("b"));
    a.set_state(at(500.0, 500.0));
    b.set_state(at(0.0, 0.0));
    let spawn = next_player_event(&mut [&mut a, &mut b], 0);
    assert!(
        matches!(
            spawn,
            PlayerEvent::Spawn {
                placed: false,
                health: 100,
                ..
            }
        ),
        "put in the world where it is: {spawn:?}"
    );
    // it had gone elsewhere before it was told, and that is where it is seen
    a.set_state(at(-900.0, 40.0));
    let seen = pump(&mut [&mut a, &mut b], Duration::from_secs(5), |clients| {
        position_of(clients[1], "a") == Some([-900.0, 40.0, 13.0])
    });
    assert!(seen, "a is seen where it went");
}

fn health_of(client: &Client, name: &str) -> Option<u8> {
    client
        .remotes()
        .find(|remote| remote.name == name)
        .and_then(|remote| remote.sample)
        .map(|(state, _)| state.health)
}

#[test]
fn bullets_hurt_kill_and_the_dead_come_back() {
    let (server, mut a, mut b) = with_two_armed(Config::default());
    let target = b.player_id().unwrap();
    let shooter = a.player_id().unwrap();

    // an M4's bullet takes 30
    a.hit(target, 31, 0);
    let hurt = next_player_event(&mut [&mut a, &mut b], 1);
    assert!(
        matches!(hurt, PlayerEvent::Health { health: 70, by, weapon: 31, .. } if by == shooter),
        "{hurt:?}"
    );
    let seen = pump(&mut [&mut a, &mut b], Duration::from_secs(5), |clients| {
        health_of(clients[0], "b") == Some(70)
    });
    assert!(seen, "the others are told its health");

    // its own game can lower its health, not raise it
    b.set_state(PlayerState {
        health: 100,
        ..at(10.0, 0.0)
    });
    pump(&mut [&mut a, &mut b], Duration::from_millis(300), |_| false);
    assert_eq!(health_of(&a, "b"), Some(70));
    b.set_state(PlayerState {
        health: 55,
        ..at(10.0, 0.0)
    });
    let seen = pump(&mut [&mut a, &mut b], Duration::from_secs(5), |clients| {
        health_of(clients[0], "b") == Some(55)
    });
    assert!(seen, "a fall counts");

    // two more bullets kill it: everybody is told, and it's put back in the world after the delay
    a.hit(target, 31, 0);
    a.hit(target, 31, 0);
    let mut died = [false, false];
    let mut back = None;
    let started = Instant::now();
    while !(died[0] && died[1] && back.is_some()) && started.elapsed() < Duration::from_secs(5) {
        for (index, client) in [&mut a, &mut b].into_iter().enumerate() {
            client.update();
            while let Some(event) = client.poll_player_event() {
                match event {
                    PlayerEvent::Death {
                        player_id, killer, ..
                    } if player_id == target && killer == shooter => died[index] = true,
                    PlayerEvent::Spawn {
                        health, position, ..
                    } if index == 1 => back = Some((health, position)),
                    _ => {}
                }
            }
        }
        sleep(Duration::from_millis(10));
    }
    let done = died[0] && died[1] && back.is_some();
    assert!(done, "died: {died:?}, back: {back:?}");
    // the next spawn point in turn
    assert_eq!(back, Some((100, [0.0, 0.0, 13.0])));

    // where it died it counts for nothing; alive where the server put it, it does
    b.set_state(at(10.0, 0.0));
    pump(&mut [&mut a, &mut b], Duration::from_millis(300), |_| false);
    assert_ne!(health_of(&a, "b"), Some(100));
    b.set_state(at(1.0, 0.0));
    let seen = pump(&mut [&mut a, &mut b], Duration::from_secs(5), |clients| {
        health_of(clients[0], "b") == Some(100)
            && position_of(clients[0], "b") == Some([1.0, 0.0, 13.0])
    });
    assert!(seen, "it's back with its health");
    let stats = server.stop();
    assert_eq!((stats.hits, stats.deaths), (3, 1));
    assert_eq!(stats.violations(), 0);
}

#[test]
fn a_cheats_bullets_and_weapons_are_refused() {
    let mut config = Config::default();
    config.max_hits_per_second = 5;
    let (server, mut a, mut b) = with_two_armed(config);
    let target = b.player_id().unwrap();

    // a weapon it doesn't hold, a weapon that isn't a gun, itself, a player that doesn't exist
    a.hit(target, 22, 0);
    a.hit(target, 4, 0);
    a.hit(a.player_id().unwrap(), 31, 0);
    a.hit(999, 31, 0);
    // a player out of the gun's reach
    b.set_state(at(10.0, 60.0));
    pump(&mut [&mut a, &mut b], Duration::from_millis(1500), |_| {
        false
    });
    b.set_state(at(10.0, 120.0));
    pump(&mut [&mut a, &mut b], Duration::from_millis(1500), |_| {
        false
    });
    b.set_state(at(10.0, 180.0));
    let far = pump(&mut [&mut a, &mut b], Duration::from_secs(5), |clients| {
        position_of(clients[0], "b") == Some([10.0, 180.0, 13.0])
    });
    assert!(far, "it ran out of reach");
    a.hit(target, 31, 0);
    pump(&mut [&mut a, &mut b], Duration::from_millis(300), |_| false);
    assert_eq!(health_of(&a, "b"), Some(100), "none of them hurt");

    // a weapon the server didn't give: its states don't count
    a.set_state(PlayerState {
        weapon: 38,
        ..at(3.0, 0.0)
    });
    pump(&mut [&mut a, &mut b], Duration::from_millis(300), |_| false);
    assert_eq!(position_of(&b, "a"), Some([0.0, 0.0, 13.0]));

    // more bullets than a gun fires
    a.set_state(PlayerState {
        weapon: 31,
        ..at(0.0, 0.0)
    });
    pump(&mut [&mut a, &mut b], Duration::from_millis(300), |_| false);
    for _ in 0..40 {
        a.hit(target, 31, 0);
    }
    pump(&mut [&mut a, &mut b], Duration::from_millis(300), |_| false);
    let stats = server.stop();
    assert_eq!(stats.hits, 0);
    assert!(stats.bad_hit >= 3, "{}", stats.bad_hit);
    assert!(stats.hits_refused >= 2, "{}", stats.hits_refused);
    assert!(stats.bad_weapon >= 1);
    assert!(stats.too_many_messages >= 30, "{}", stats.too_many_messages);
}

fn armour_of(client: &Client, name: &str) -> Option<u8> {
    client
        .remotes()
        .find(|remote| remote.name == name)
        .and_then(|remote| remote.sample)
        .map(|(state, _)| state.armour)
}

/// What the server says of `b`'s health and armour once nothing more comes.
fn settle(a: &mut Client, b: &mut Client) -> (u8, u8) {
    pump(&mut [a, b], Duration::from_millis(400), |_| false);
    (health_of(a, "b").unwrap(), armour_of(a, "b").unwrap())
}

#[test]
fn armour_takes_the_hits_first() {
    let mut config = Config::default();
    config.armour = 50;
    let (server, mut a, mut b) = with_two_armed(config);
    let target = b.player_id().unwrap();
    // its game hasn't given it its armour yet: that isn't armour lost
    assert_eq!(settle(&mut a, &mut b), (100, 50));
    b.set_state(PlayerState {
        armour: 50,
        ..at(10.0, 0.0)
    });
    assert_eq!(settle(&mut a, &mut b), (100, 50));

    a.hit(target, 31, 0);
    let hurt = next_player_event(&mut [&mut a, &mut b], 1);
    assert!(
        matches!(
            hurt,
            PlayerEvent::Health {
                health: 100,
                armour: 20,
                ..
            }
        ),
        "{hurt:?}"
    );
    // the next one takes what's left of the armour, and the rest from its health
    a.hit(target, 31, 0);
    assert_eq!(settle(&mut a, &mut b), (90, 0));

    // its game can say it has less armour, never more
    b.set_state(PlayerState {
        armour: 100,
        ..at(10.0, 0.0)
    });
    assert_eq!(settle(&mut a, &mut b), (90, 0));
    assert_eq!(server.stop().violations(), 0);
}

#[test]
fn fists_and_blades_reach_an_arms_length() {
    let mut config = Config::default();
    config.loadout = vec![(22, 100), (8, 1)];
    let (server, mut a, mut b) = with_two_armed(config);
    let target = b.player_id().unwrap();

    // ten metres away: a blade doesn't reach, a bullet would
    a.hit(target, 8, 0);
    assert_eq!(settle(&mut a, &mut b), (100, 0));
    b.set_state(at(2.0, 0.0));
    let near = pump(&mut [&mut a, &mut b], Duration::from_secs(5), |clients| {
        position_of(clients[0], "b") == Some([2.0, 0.0, 13.0])
    });
    assert!(near);
    a.hit(target, 8, 0);
    assert_eq!(settle(&mut a, &mut b), (65, 0));
    // fists are everybody's, when nothing is in its hands
    a.hit(target, 0, 0);
    assert_eq!(settle(&mut a, &mut b), (65, 0));
    a.set_state(at(0.0, 0.0));
    pump(&mut [&mut a, &mut b], Duration::from_millis(300), |_| false);
    a.hit(target, 0, 0);
    assert_eq!(settle(&mut a, &mut b), (60, 0));
    let stats = server.stop();
    assert_eq!((stats.hits, stats.hits_refused, stats.bad_hit), (2, 1, 1));
}

#[test]
fn a_gun_hits_as_fast_as_it_fires_and_as_long_as_it_has_ammunition() {
    let mut config = Config::default();
    config.loadout = vec![(31, 100), (22, 3)];
    config.armour = 100;
    let (server, mut a, mut b) = with_two_armed(config);
    let target = b.player_id().unwrap();

    // a pistol makes six hits a second, and has two seconds' worth in hand at most; it has three rounds
    for _ in 0..3 {
        a.hit(target, 22, 0);
    }
    assert_eq!(settle(&mut a, &mut b), (100, 25));
    sleep(Duration::from_secs(1));
    a.hit(target, 22, 0);
    assert_eq!(settle(&mut a, &mut b), (100, 25));
    let stats = server.stop();
    assert_eq!((stats.hits, stats.hits_refused), (3, 1));
    assert_eq!(stats.violations(), 0);

    let mut config = Config::default();
    config.loadout = vec![(31, 100), (24, 100)];
    config.armour = 100;
    let (server, mut a, mut b) = with_two_armed(config);
    let target = b.player_id().unwrap();
    // a desert eagle makes four hits a second: of forty at once, eight count at most
    for _ in 0..40 {
        a.hit(target, 24, 0);
    }
    pump(&mut [&mut a, &mut b], Duration::from_millis(400), |_| false);
    let stats = server.stop();
    assert!(stats.hits >= 1 && stats.hits <= 10, "{}", stats.hits);
    assert_eq!(stats.hits + stats.hits_refused, 40);
}

/// A bullet in the head takes twice as much; a blast takes less the further it was.
#[test]
fn where_a_bullet_lands_and_how_far_a_blast_was_count() {
    let (server, mut a, mut b) = with_two_armed(Config::default());
    let target = b.player_id().unwrap();
    a.hit(target, 31, sao_core::proto::PART_HEAD);
    assert_eq!(settle(&mut a, &mut b), (40, 0));
    server.stop();

    let mut config = Config::default();
    config.loadout = vec![(22, 100), (16, 3)];
    let (server, mut a, mut b) = with_two_armed(config);
    let target = b.player_id().unwrap();
    a.projectile(16, [0.0, 1.0, 14.0], [5.0, 0.0, 5.0]);
    // 8.1 of its 9 m away: a fifth of the 250 it takes at its foot
    a.blast(16, [1.9, 0.0, 13.0]);
    a.hit(target, 16, 0);
    assert_eq!(settle(&mut a, &mut b), (50, 0));
    // out of its reach
    a.projectile(16, [0.0, 1.0, 14.0], [5.0, 0.0, 5.0]);
    pump(&mut [&mut a, &mut b], Duration::from_secs(4), |_| false);
    a.blast(16, [0.5, 0.0, 13.0]);
    a.hit(target, 16, 0);
    assert_eq!(settle(&mut a, &mut b), (50, 0));
    let stats = server.stop();
    assert_eq!((stats.hits, stats.hits_refused), (1, 1));
    assert_eq!(stats.violations(), 0);
}

/// A crash between two players' vehicles, as one game decides it for the other's: passed on to that one's game
/// when it can be so, dropped when it isn't the sender's vehicle that hit or the two never moved that fast.
#[test]
fn a_crash_one_game_decides_is_passed_on_only_if_it_can_be_so() {
    let (server, mut driver, mut watcher, vehicle_id) = with_a_vehicle(Config::default());
    watcher.register_vehicle(5, 411, vehicle_at(14.0, 10.0));
    let other_id = loop {
        if let VehicleEvent::Registered {
            token: 5,
            vehicle_id,
        } = next_event(&mut [&mut driver, &mut watcher], 1)
        {
            break vehicle_id;
        }
    };
    driver.set_state(sat_in(vehicle_id, 0, 11.0, 10.0));
    watcher.set_state(sat_in(other_id, 0, 14.0, 10.0));
    driver.set_vehicle(
        vehicle_id,
        VehicleState {
            velocity: [20.0, 0.0, 0.0],
            ..vehicle_at(11.0, 10.0)
        },
    );
    watcher.set_vehicle(other_id, vehicle_at(14.0, 10.0));
    assert!(pump(
        &mut [&mut driver, &mut watcher],
        Duration::from_secs(5),
        |clients| seen_vehicle(clients[1], vehicle_id)
            .map_or(false, |vehicle| vehicle.state.velocity[0] == 20.0)
            && clients[0].owns_vehicle(vehicle_id)
            && clients[1].owns_vehicle(other_id)
    ));
    // harder than the two were moving; with a vehicle that isn't the sender's; on the sender's own
    driver.vehicle_crash(
        other_id,
        vehicle_id,
        777,
        0,
        [0.0; 3],
        [0.0; 4],
        [60.0, 0.0, 0.0],
        [0.0; 3],
    );
    driver.vehicle_crash(
        other_id,
        other_id,
        777,
        0,
        [0.0; 3],
        [0.0; 4],
        [5.0, 0.0, 0.0],
        [0.0; 3],
    );
    driver.vehicle_crash(
        vehicle_id,
        vehicle_id,
        777,
        0,
        [0.0; 3],
        [0.0; 4],
        [5.0, 0.0, 0.0],
        [0.0; 3],
    );
    driver.vehicle_crash(
        other_id,
        vehicle_id,
        777,
        0,
        [0.0; 3],
        [0.0; 4],
        [5.0, 0.0, 0.0],
        [0.0, 0.0, 30.0],
    );
    // left further from where it is than a crash throws a car, or turned as nothing is
    driver.vehicle_crash(
        other_id,
        vehicle_id,
        777,
        1,
        [40.0, 10.0, 13.0],
        [0.0, 0.0, 0.6, 0.8],
        [5.0, 0.0, 0.0],
        [0.0; 3],
    );
    driver.vehicle_crash(
        other_id,
        vehicle_id,
        777,
        1,
        [15.0, 10.0, 13.0],
        [0.0, 0.0, 3.0, 4.0],
        [5.0, 0.0, 0.0],
        [0.0; 3],
    );
    // and one that can be
    driver.vehicle_crash(
        other_id,
        vehicle_id,
        777,
        0,
        [0.0; 3],
        [0.0; 4],
        [15.0, 1.0, 0.0],
        [0.0, 0.0, 2.0],
    );
    let told = loop {
        if let PlayerEvent::VehicleCrash {
            vehicle_id,
            by,
            time,
            part,
            push,
            spin,
            ..
        } = next_player_event(&mut [&mut driver, &mut watcher], 1)
        {
            break (vehicle_id, by, time, part, push, spin);
        }
    };
    assert_eq!(
        told,
        (
            other_id,
            vehicle_id,
            777,
            0,
            [15.0, 1.0, 0.0],
            [0.0, 0.0, 2.0]
        )
    );
    let stats = server.stop();
    assert_eq!((stats.crashes, stats.crashes_refused), (1, 6));
    assert_eq!(stats.violations(), 0);
}

/// A bullet on a vehicle is passed on to the game that simulates it, and a death in it is the shooter's doing.
#[test]
fn a_vehicle_is_hit_through_its_owner_and_a_death_in_it_is_credited() {
    let (server, mut a, mut b) = with_two_armed(Config::default());
    let shooter = a.player_id().unwrap();
    let victim = b.player_id().unwrap();
    b.register_vehicle(5, 411, vehicle_at(11.0, 0.0));
    let vehicle_id = loop {
        if let VehicleEvent::Registered {
            token: 5,
            vehicle_id,
        } = next_event(&mut [&mut a, &mut b], 1)
        {
            break vehicle_id;
        }
    };
    b.set_state(sat_in(vehicle_id, 0, 11.0, 0.0));
    pump(&mut [&mut a, &mut b], Duration::from_millis(300), |_| false);
    a.vehicle_hit(vehicle_id, 31, 0, [11.0, 0.5, 13.0]);
    let told = loop {
        if let PlayerEvent::VehicleHit {
            vehicle_id: hit,
            player_id,
            weapon,
            damage,
            ..
        } = next_player_event(&mut [&mut a, &mut b], 1)
        {
            break (hit, player_id, weapon, damage);
        }
    };
    assert_eq!(told, (vehicle_id, shooter, 31, 30));
    // it blows up, in its owner's game, and the player in it dies there
    b.set_state(PlayerState {
        health: 0,
        ..sat_in(vehicle_id, 0, 11.0, 0.0)
    });
    let death = loop {
        if let PlayerEvent::Death {
            player_id,
            killer,
            weapon,
        } = next_player_event(&mut [&mut a, &mut b], 0)
        {
            break (player_id, killer, weapon);
        }
    };
    assert_eq!(death, (victim, shooter, 51));
    let stats = server.stop();
    assert_eq!(stats.vehicle_hits, 1);
    assert_eq!(stats.violations(), 0);
}

/// A player isn't put back in the world into a vehicle: with one on the place, it is put beside.
#[test]
fn a_player_is_put_back_beside_a_vehicle_that_is_on_the_place() {
    let (server, mut a, mut b) = with_two_armed(Config::default());
    // a car on the first place, which is where the next player is put
    a.register_vehicle(5, 411, vehicle_at(0.5, 0.0));
    loop {
        if let VehicleEvent::Registered { token: 5, .. } = next_event(&mut [&mut a, &mut b], 0) {
            break;
        }
    }
    pump(&mut [&mut a, &mut b], Duration::from_millis(300), |_| false);
    b.set_state(PlayerState {
        health: 0,
        ..at(10.0, 0.0)
    });
    let back = loop {
        if let PlayerEvent::Spawn { position, .. } = next_player_event(&mut [&mut a, &mut b], 1) {
            break position;
        }
    };
    let away = (back[0] - 0.5).hypot(back[1]);
    assert!(
        away > 4.5 && away < 12.0,
        "put {away} m from the car: {back:?}"
    );
    assert_eq!(back[2], 13.0);
    server.stop();
}

/// A player that says another's fire is burning it, and dies of it, was killed by that player.
#[test]
fn a_death_by_fire_is_the_doing_of_whoever_lit_it() {
    let mut config = Config::default();
    config.loadout = vec![(22, 100), (37, 100)];
    let (server, mut a, mut b) = with_two_armed(config);
    let burner = a.player_id().unwrap();
    let victim = b.player_id().unwrap();
    b.hurt(burner, 37);
    // (a weapon that player wasn't given isn't believed)
    b.hurt(burner, 18);
    pump(&mut [&mut a, &mut b], Duration::from_millis(300), |_| false);
    b.set_state(PlayerState {
        health: 0,
        ..at(10.0, 0.0)
    });
    let death = loop {
        if let PlayerEvent::Death {
            player_id,
            killer,
            weapon,
        } = next_player_event(&mut [&mut a, &mut b], 0)
        {
            break (player_id, killer, weapon);
        }
    };
    assert_eq!(death, (victim, burner, 37));
    server.stop();
}

/// From a vehicle's seat only the guns held in one hand hit.
#[test]
fn from_a_seat_only_some_guns_hit() {
    let (server, mut a, mut b) = with_two_armed(Config::default());
    let target = b.player_id().unwrap();
    a.register_vehicle(5, 411, vehicle_at(1.0, 0.0));
    let vehicle_id = loop {
        if let VehicleEvent::Registered {
            token: 5,
            vehicle_id,
        } = next_event(&mut [&mut a, &mut b], 0)
        {
            break vehicle_id;
        }
    };
    // an M4 from the seat, then a pistol
    a.set_state(PlayerState {
        weapon: 31,
        ..sat_in(vehicle_id, 0, 1.0, 0.0)
    });
    pump(&mut [&mut a, &mut b], Duration::from_millis(300), |_| false);
    a.hit(target, 31, 0);
    assert_eq!(settle(&mut a, &mut b), (100, 0));
    a.set_state(PlayerState {
        weapon: 22,
        ..sat_in(vehicle_id, 0, 1.0, 0.0)
    });
    pump(&mut [&mut a, &mut b], Duration::from_millis(300), |_| false);
    a.hit(target, 22, 0);
    assert_eq!(settle(&mut a, &mut b), (75, 0));
    let stats = server.stop();
    assert_eq!((stats.hits, stats.hits_refused), (1, 1));
    assert_eq!(stats.violations(), 0);
}

fn next_projectile(clients: &mut [&mut Client], of: usize) -> Option<(u16, u8, [f32; 3])> {
    let started = Instant::now();
    while started.elapsed() < Duration::from_millis(600) {
        for client in clients.iter_mut() {
            client.update();
        }
        while let Some(event) = clients[of].poll_player_event() {
            if let PlayerEvent::Projectile {
                player_id,
                weapon,
                position,
                ..
            } = event
            {
                return Some((player_id, weapon, position));
            }
        }
        sleep(Duration::from_millis(10));
    }
    None
}

#[test]
fn what_is_thrown_is_shown_to_the_others_and_hurts_only_then() {
    let mut config = Config::default();
    config.loadout = vec![(22, 100), (39, 2), (16, 1)];
    let (server, mut a, mut b) = with_two_armed(config);
    let target = b.player_id().unwrap();
    let thrower = a.player_id().unwrap();

    // a blast with nothing thrown
    a.hit(target, 16, 0);
    assert_eq!(settle(&mut a, &mut b), (100, 0));

    // a grenade: the other is told, and its blast counts
    a.projectile(16, [0.0, 1.0, 14.0], [5.0, 0.0, 5.0]);
    assert_eq!(
        next_projectile(&mut [&mut a, &mut b], 1),
        Some((thrower, 16, [0.0, 1.0, 14.0]))
    );
    // (it goes off 8.1 m from the other, a fifth of what it takes at its foot: where is passed on too)
    a.blast(16, [1.9, 0.0, 13.0]);
    a.hit(target, 16, 0);
    assert_eq!(settle(&mut a, &mut b), (50, 0));
    let started = Instant::now();
    let mut told = None;
    while told.is_none() && started.elapsed() < Duration::from_millis(600) {
        a.update();
        b.update();
        while let Some(event) = b.poll_player_event() {
            if let PlayerEvent::Blast {
                player_id,
                weapon,
                position,
            } = event
            {
                told = Some((player_id, weapon, position));
            }
        }
        sleep(Duration::from_millis(10));
    }
    assert_eq!(told, Some((thrower, 16, [1.9, 0.0, 13.0])));
    // it had one
    a.projectile(16, [0.0, 1.0, 14.0], [5.0, 0.0, 5.0]);
    assert_eq!(next_projectile(&mut [&mut a, &mut b], 1), None);

    // a satchel charge hurts once it's set off; the detonator with nothing laid does nothing
    a.projectile(39, [0.0, 1.0, 14.0], [5.0, 0.0, 5.0]);
    assert!(next_projectile(&mut [&mut a, &mut b], 1).is_some());
    a.projectile(40, [0.0; 3], [0.0; 3]);
    assert_eq!(
        next_projectile(&mut [&mut a, &mut b], 1).map(|(_, weapon, _)| weapon),
        Some(40)
    );
    a.projectile(40, [0.0; 3], [0.0; 3]);
    assert_eq!(next_projectile(&mut [&mut a, &mut b], 1), None);

    // from too far from its player, too fast, of a weapon it wasn't given, of one that isn't thrown
    a.projectile(39, [300.0, 1.0, 14.0], [5.0, 0.0, 5.0]);
    a.projectile(39, [0.0, 1.0, 14.0], [5000.0, 0.0, 5.0]);
    a.projectile(35, [0.0, 1.0, 14.0], [5.0, 0.0, 5.0]);
    a.projectile(22, [0.0, 1.0, 14.0], [5.0, 0.0, 5.0]);
    assert_eq!(next_projectile(&mut [&mut a, &mut b], 1), None);
    let stats = server.stop();
    assert_eq!(
        (
            stats.projectiles,
            stats.projectiles_refused,
            stats.bad_projectile
        ),
        (3, 4, 2)
    );
    assert_eq!((stats.hits, stats.hits_refused), (1, 1));
}

/// A line of chat is cleaned and passed on to everybody, the one that said it too; too many at once are dropped.
#[test]
fn a_line_of_chat_reaches_everybody() {
    let (server, mut a, mut b) = with_two_armed(Config::default());
    let speaker = a.player_id().unwrap();
    a.chat("  gg la team 🎉\n ");
    a.chat("   ");
    let mut heard = [None, None];
    let started = Instant::now();
    while heard.iter().any(|line| line.is_none()) && started.elapsed() < Duration::from_secs(2) {
        for (client, heard) in [&mut a, &mut b].into_iter().zip(heard.iter_mut()) {
            client.update();
            if let Some(line) = client.poll_chat() {
                *heard = Some(line);
            }
        }
        sleep(Duration::from_millis(10));
    }
    let line = Some((speaker, "gg la team 🎉".to_string()));
    assert_eq!(heard, [line.clone(), line]);
    assert_eq!(b.name_of(speaker), a.name_of(speaker));

    for count in 0..10 {
        a.chat(&format!("spam {count}"));
    }
    pump(&mut [&mut a, &mut b], Duration::from_millis(600), |_| false);
    let mut lines = 0;
    while b.poll_chat().is_some() {
        lines += 1;
    }
    assert_eq!(lines, 4); // five within the window, the first line counted
    let stats = server.stop();
    assert_eq!((stats.chat_lines, stats.chat_refused), (5, 6));
    assert_eq!(stats.violations(), 0);
}

#[test]
fn a_player_changes_its_looks_and_everybody_sees_it() {
    let (server, mut a, mut b) = with_two_armed(Config::default());
    let changer = a.player_id().unwrap();
    a.set_skin(105);
    pump(&mut [&mut a, &mut b], Duration::from_millis(300), |_| false);
    assert_eq!(a.own_skin(), 105);
    assert_eq!(
        b.remotes()
            .find(|remote| remote.id == changer)
            .unwrap()
            .skin,
        105
    );
    // not a ped of the game's: it keeps the one it has
    sleep(Duration::from_millis(1100));
    a.set_skin(400);
    pump(&mut [&mut a, &mut b], Duration::from_millis(300), |_| false);
    assert_eq!(a.own_skin(), 105);
    // a player that joins after is told
    let stats = server.stop();
    assert_eq!(stats.violations(), 0);
}

#[test]
fn the_scores_count_kills_and_deaths() {
    let (server, mut a, mut b) = with_two_armed(Config::default());
    let (shooter, target) = (a.player_id().unwrap(), b.player_id().unwrap());
    for _ in 0..4 {
        a.hit(target, 31, 0);
    }
    pump(&mut [&mut a, &mut b], Duration::from_millis(300), |_| false);
    b.ask_scores();
    pump(&mut [&mut a, &mut b], Duration::from_millis(300), |_| false);
    let (total, rows) = b.scores();
    assert_eq!(total, 2);
    let rows: Vec<(u16, u16, u16)> = rows
        .iter()
        .map(|row| (row.player_id, row.kills, row.deaths))
        .collect();
    assert_eq!(rows, vec![(shooter, 1, 0), (target, 0, 1)]);
    server.stop();
}

#[test]
fn a_client_is_told_the_worlds_clock_and_weather() {
    let config = Config {
        clock_start: (22, 30),
        weathers: vec![8],
        ..Config::default()
    };
    let (server, mut a, mut b) = with_two_armed(config);
    pump(&mut [&mut a, &mut b], Duration::from_millis(200), |_| false);
    assert_eq!(a.take_world(), Some((22, 30, 8)));
    assert_eq!(a.take_world(), None);
    assert_eq!(b.take_world(), Some((22, 30, 8)));
    server.stop();
}

/// The event the client is told next that is one of the kinds wanted.
fn next_event_where(
    clients: &mut [&mut Client],
    of: usize,
    wanted: impl Fn(&VehicleEvent) -> bool,
) -> VehicleEvent {
    let started = Instant::now();
    loop {
        assert!(
            started.elapsed() < Duration::from_secs(5),
            "the event comes"
        );
        let event = next_event(clients, of);
        if wanted(&event) {
            return event;
        }
    }
}

/// A driver locks its vehicle: nobody else is given a seat in it, at a door or by force, until it unlocks it; and
/// only the driver's word counts.
#[test]
fn a_locked_vehicle_gives_no_seat_but_to_who_locked_it() {
    let config = Config {
        driver_locks: true,
        jack_time: Duration::from_millis(300),
        ..Config::default()
    };
    let (server, mut driver, mut thief, vehicle_id) = with_a_vehicle(config);
    driver.set_state(sat_in(vehicle_id, 0, 11.0, 10.0));
    pump(
        &mut [&mut driver, &mut thief],
        Duration::from_millis(300),
        |_| false,
    );
    // (somebody that isn't at its wheel can't lock it)
    thief.lock_vehicle(vehicle_id, true);
    pump(
        &mut [&mut driver, &mut thief],
        Duration::from_millis(300),
        |_| false,
    );
    driver.lock_vehicle(vehicle_id, true);
    let locked = |event: &VehicleEvent| matches!(event, VehicleEvent::Locked { .. });
    assert_eq!(
        next_event_where(&mut [&mut driver, &mut thief], 1, locked),
        VehicleEvent::Locked {
            vehicle_id,
            locked: true
        }
    );
    // for the player that locked it, it isn't: told so last
    let mut own = next_event_where(&mut [&mut driver, &mut thief], 0, locked);
    if own
        == (VehicleEvent::Locked {
            vehicle_id,
            locked: true,
        })
    {
        own = next_event_where(&mut [&mut driver, &mut thief], 0, locked);
    }
    assert_eq!(
        own,
        VehicleEvent::Locked {
            vehicle_id,
            locked: false
        }
    );
    // a free seat is refused, and so is the door of the driver's
    thief.set_state(sat_in(vehicle_id, 1, 11.0, 10.0));
    assert_eq!(
        next_event_where(&mut [&mut driver, &mut thief], 1, |event| !locked(event)),
        VehicleEvent::SeatRefused { vehicle_id }
    );
    // (somebody else can't unlock it)
    thief.lock_vehicle(vehicle_id, false);
    pump(
        &mut [&mut driver, &mut thief],
        Duration::from_millis(300),
        |_| false,
    );
    driver.lock_vehicle(vehicle_id, false);
    assert_eq!(
        next_event_where(&mut [&mut driver, &mut thief], 1, locked),
        VehicleEvent::Locked {
            vehicle_id,
            locked: false
        }
    );
    assert!(driver.owns_vehicle(vehicle_id));
    server.stop();
}

/// With no word from the server's owner or its gamemode, a game can't lock a vehicle: it is not every game's rule.
#[test]
fn a_drivers_game_locks_nothing_unless_the_server_lets_it() {
    let (server, mut driver, mut thief, vehicle_id) = with_a_vehicle(Config::default());
    driver.set_state(sat_in(vehicle_id, 0, 11.0, 10.0));
    pump(
        &mut [&mut driver, &mut thief],
        Duration::from_millis(300),
        |_| false,
    );
    driver.lock_vehicle(vehicle_id, true);
    pump(
        &mut [&mut driver, &mut thief],
        Duration::from_millis(300),
        |_| false,
    );
    // the free seat is still given
    thief.set_state(sat_in(vehicle_id, 1, 11.0, 10.0));
    assert!(pump(
        &mut [&mut driver, &mut thief],
        Duration::from_secs(5),
        |clients| {
            clients[0].remotes().any(|remote| {
                remote.sample.map_or(false, |(state, _)| {
                    state.flags & state_flags::VEHICLE != 0 && state.seat == 1
                })
            })
        }
    ));
    server.stop();
}

/// A passenger's seat is taken as the driver's is: by a player that was at its door.
#[test]
fn a_passenger_is_pulled_out_by_a_player_that_was_at_its_door() {
    let config = Config {
        jack_time: Duration::from_millis(300),
        ..Config::default()
    };
    let (server, mut rider, mut puller, vehicle_id) = with_a_vehicle(config);
    rider.set_state(sat_in(vehicle_id, 1, 11.0, 10.0));
    pump(
        &mut [&mut rider, &mut puller],
        Duration::from_millis(300),
        |_| false,
    );
    // sat there without having been at its door: the seat stays the passenger's
    puller.set_state(sat_in(vehicle_id, 1, 11.0, 10.0));
    assert_eq!(
        next_event(&mut [&mut rider, &mut puller], 1),
        VehicleEvent::SeatRefused { vehicle_id }
    );
    puller.set_state(PlayerState {
        flags: state_flags::ENTERING,
        vehicle_id,
        seat: 1,
        ..at(12.0, 10.0)
    });
    pump(
        &mut [&mut rider, &mut puller],
        Duration::from_millis(500),
        |_| false,
    );
    puller.set_state(sat_in(vehicle_id, 1, 11.0, 10.0));
    assert_eq!(
        next_event_where(&mut [&mut rider, &mut puller], 0, |event| {
            matches!(event, VehicleEvent::SeatRefused { .. })
        }),
        VehicleEvent::SeatRefused { vehicle_id }
    );
    let stats = server.stop();
    assert_eq!(stats.seats_taken, 1);
}

#[test]
fn a_driver_is_pulled_out_by_a_player_that_was_at_its_door() {
    let config = Config {
        jack_time: Duration::from_millis(300),
        ..Config::default()
    };
    let (server, mut driver, mut thief, vehicle_id) = with_a_vehicle(config);
    driver.set_state(sat_in(vehicle_id, 0, 11.0, 10.0));
    assert!(pump(
        &mut [&mut driver, &mut thief],
        Duration::from_secs(5),
        |clients| {
            clients[1].remotes().any(|remote| {
                remote
                    .sample
                    .map_or(false, |(state, _)| state.flags & state_flags::VEHICLE != 0)
            })
        }
    ));

    // sat at the wheel without having been at its door: the seat stays the driver's
    thief.set_state(sat_in(vehicle_id, 0, 11.0, 10.0));
    assert_eq!(
        next_event(&mut [&mut driver, &mut thief], 1),
        VehicleEvent::SeatRefused { vehicle_id }
    );

    // at its door: the others see it there, and the driver still drives
    let at_the_door = PlayerState {
        flags: state_flags::ENTERING,
        vehicle_id,
        seat: 0,
        ..at(12.0, 10.0)
    };
    thief.set_state(at_the_door);
    assert!(pump(
        &mut [&mut driver, &mut thief],
        Duration::from_secs(5),
        |clients| {
            clients[0].remotes().any(|remote| {
                remote
                    .sample
                    .map_or(false, |(state, _)| state == at_the_door)
            })
        }
    ));
    pump(
        &mut [&mut driver, &mut thief],
        Duration::from_millis(400),
        |_| false,
    );
    assert!(driver.owns_vehicle(vehicle_id));

    // it pulls the driver out and sits: the seat and the vehicle are its own, and the driver's game is told
    thief.set_state(sat_in(vehicle_id, 0, 11.0, 10.0));
    let started = Instant::now();
    loop {
        assert!(
            started.elapsed() < Duration::from_secs(5),
            "the driver is told"
        );
        if next_event(&mut [&mut driver, &mut thief], 0)
            == (VehicleEvent::SeatRefused { vehicle_id })
        {
            break;
        }
    }
    assert!(pump(
        &mut [&mut driver, &mut thief],
        Duration::from_secs(5),
        |clients| { clients[1].owns_vehicle(vehicle_id) && !clients[0].owns_vehicle(vehicle_id) }
    ));
    // the driver's game still saying it sits there changes nothing
    pump(
        &mut [&mut driver, &mut thief],
        Duration::from_millis(300),
        |_| false,
    );
    assert!(thief.owns_vehicle(vehicle_id));
    let stats = server.stop();
    assert_eq!(stats.seats_taken, 1);
}

#[test]
fn a_command_in_the_chat_is_the_servers_to_take_and_answered_to_its_player_only() {
    for commands in [true, false] {
        let (server, mut a, mut b) = with_two_armed(Config {
            commands,
            ..Config::default()
        });
        a.chat("/weapon 31 200");
        a.chat("/time 22:30");
        pump(&mut [&mut a, &mut b], Duration::from_millis(400), |_| false);
        let mut answers = Vec::new();
        while let Some(line) = a.poll_chat() {
            answers.push(line);
        }
        let expected: Vec<(u16, String)> = if commands {
            vec![(0, "weapon 31, 200 rounds".into()), (0, "22:30".into())]
        } else {
            vec![(0, "this server has no commands".into()); 2]
        };
        assert_eq!(answers, expected);
        assert_eq!(b.poll_chat(), None);
        if commands {
            assert_eq!(
                b.take_world().map(|(hour, minute, _)| (hour, minute)),
                Some((22, 30))
            );
        }
        let stats = server.stop();
        assert_eq!((stats.chat_lines, stats.violations()), (0, 0));
    }
}

#[test]
fn a_pose_is_the_servers_and_the_far_players_are_told() {
    let (server, mut a, mut b) = with_two_armed(Config {
        commands: true,
        ..Config::default()
    });
    let dancer = a.player_id().unwrap();
    a.chat("/dance2");
    pump(&mut [&mut a, &mut b], Duration::from_millis(2500), |_| {
        false
    });
    assert_eq!(a.own_pose().action, sao_core::proto::action::DANCE_2);
    let seen = b.remotes().find(|remote| remote.id == dancer).unwrap();
    assert_eq!(
        (seen.pose.action, seen.pose.serial),
        (sao_core::proto::action::DANCE_2, 1)
    );
    assert!(seen.far.is_some());
    // its own to end, not to start
    a.end_pose();
    pump(&mut [&mut a, &mut b], Duration::from_millis(300), |_| false);
    assert_eq!(a.own_pose().action, 0);
    assert_eq!(
        b.remotes()
            .find(|remote| remote.id == dancer)
            .unwrap()
            .pose
            .action,
        0
    );
    assert_eq!(server.stop().violations(), 0);
}
