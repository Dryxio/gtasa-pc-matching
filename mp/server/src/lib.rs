//! The dedicated server: it accepts connections, checks what each client says about itself, and sends each client
//! the players nearest to it within a byte budget (mp/docs/architecture.md, decisions 1, 3 and 6; security.md).
//!
//! Phase 2's first form: players on foot, one space, no grid yet (every pair is looked at each tick).

use std::collections::HashMap;
use std::io;
use std::net::{SocketAddr, UdpSocket};
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::{Duration, Instant};

use sao_core::conn::{peek_data_header, Connection, OpenError, MAX_UNACKED};
use sao_core::crypto::{derive_session_keys, Cipher, CookieSecret, Direction, KeyPair};
use sao_core::handshake::{self, Cookie, COOKIE_LIFETIME};
use sao_core::proto::{
    clean_name, packet, reject, Message, PlayerState, SnapshotEntry, MAX_DATAGRAM,
    MAX_SNAPSHOT_ENTRIES, PROTOCOL_VERSION, SNAPSHOT_HEADER_LENGTH, TICK_RATE, TIMEOUT_MS,
};

#[derive(Clone, Debug)]
pub struct Config {
    pub max_players: usize,
    /// a connection that says nothing for this long is closed
    pub timeout: Duration,
    /// the fastest a player may move, in the game's units a second (start value)
    pub max_speed: f32,
    /// what a sample may be off by before it counts as too fast: a late datagram makes two arrive together
    pub speed_slack: f32,
    /// the most state messages a client may send a second
    pub max_states_per_second: u32,
    /// the snapshot bytes a client is sent each tick (start value: 600 a tick is 18 kB/s)
    pub snapshot_budget: usize,
    /// distance at which a player's priority is halved
    pub priority_distance: f32,
}

impl Default for Config {
    fn default() -> Self {
        Self {
            max_players: 1000,
            timeout: Duration::from_millis(TIMEOUT_MS),
            max_speed: 150.0,
            speed_slack: 5.0,
            max_states_per_second: TICK_RATE * 2,
            snapshot_budget: 600,
            priority_distance: 50.0,
        }
    }
}

/// The world's limits a position has to be within: the map is 6000 by 6000, with room around and above it.
const WORLD_LIMIT_XY: f32 = 4000.0;
const WORLD_MIN_Z: f32 = -200.0;
const WORLD_MAX_Z: f32 = 3000.0;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Violation {
    NotFinite,
    /// commands no game sends: an unknown flag, a stick pushed further than all the way
    BadCommands,
    OutOfWorld,
    TooFast,
    TooManyMessages,
    /// a message only the server sends
    NotAClientMessage,
}

#[derive(Default, Clone, Debug)]
pub struct Stats {
    pub ticks: u64,
    pub datagrams_in: u64,
    pub datagrams_out: u64,
    pub bytes_in: u64,
    pub bytes_out: u64,
    pub connections_accepted: u64,
    pub connections_rejected: u64,
    /// handshake datagrams that were answered with nothing: wrong size, bad or expired cookie, bad keys
    pub handshakes_ignored: u64,
    pub replayed: u64,
    pub forged: u64,
    pub malformed: u64,
    /// data for a connection that doesn't exist
    pub unknown_connection: u64,
    pub not_finite: u64,
    pub bad_commands: u64,
    pub out_of_world: u64,
    pub too_fast: u64,
    pub too_many_messages: u64,
    pub not_a_client_message: u64,
    /// the longest tick, and all of them together
    pub tick_max: Duration,
    pub tick_total: Duration,
}

impl Stats {
    pub fn violations(&self) -> u64 {
        self.not_finite
            + self.bad_commands
            + self.out_of_world
            + self.too_fast
            + self.too_many_messages
            + self.not_a_client_message
    }

    fn count(&mut self, violation: Violation) {
        match violation {
            Violation::NotFinite => self.not_finite += 1,
            Violation::BadCommands => self.bad_commands += 1,
            Violation::OutOfWorld => self.out_of_world += 1,
            Violation::TooFast => self.too_fast += 1,
            Violation::TooManyMessages => self.too_many_messages += 1,
            Violation::NotAClientMessage => self.not_a_client_message += 1,
        }
    }
}

struct Player {
    id: u16,
    name: String,
    address: SocketAddr,
    public_key: [u8; 32],
    connection: Connection,
    /// the last sample accepted, the server's clock for it, and when it came
    sample: Option<(PlayerState, u32, Instant)>,
    violations: u32,
    states_this_second: u32,
    second_started: Instant,
    /// for each other player's id, the tick it was last sent to this one; 0 for never, which makes a player just
    /// arrived the first to be sent
    last_sent: Vec<u64>,
}

pub struct Server {
    socket: UdpSocket,
    keys: KeyPair,
    cookie_secret: CookieSecret,
    epoch: Instant,
    config: Config,
    players: HashMap<u32, Player>,
    by_key: HashMap<[u8; 32], u32>,
    tick: u64,
    next_tick: Instant,
    pub stats: Stats,
    /// print joins, leaves and violations
    pub verbose: bool,
}

/// What a sample has to pass before the server believes it (security.md, "What the server checks").
pub fn check_state(
    config: &Config,
    previous: Option<&(PlayerState, u32, Instant)>,
    state: &PlayerState,
    now: Instant,
) -> Result<(), Violation> {
    if !state.is_finite() {
        return Err(Violation::NotFinite);
    }
    if !state.commands_are_valid() || !state.vehicle_is_valid() {
        return Err(Violation::BadCommands);
    }
    let [x, y, z] = state.position;
    if x.abs() > WORLD_LIMIT_XY
        || y.abs() > WORLD_LIMIT_XY
        || !(WORLD_MIN_Z..=WORLD_MAX_Z).contains(&z)
    {
        return Err(Violation::OutOfWorld);
    }
    if let Some((before, _, when)) = previous {
        let seconds = now.duration_since(*when).as_secs_f32();
        let allowed = config.max_speed * seconds + config.speed_slack;
        if distance(&before.position, &state.position) > allowed {
            return Err(Violation::TooFast);
        }
    }
    Ok(())
}

fn distance(a: &[f32; 3], b: &[f32; 3]) -> f32 {
    let (dx, dy, dz) = (a[0] - b[0], a[1] - b[1], a[2] - b[2]);
    (dx * dx + dy * dy + dz * dz).sqrt()
}

impl Server {
    pub fn bind(address: &str, config: Config) -> io::Result<Self> {
        let socket = UdpSocket::bind(address)?;
        let now = Instant::now();
        Ok(Self {
            socket,
            keys: KeyPair::generate(),
            cookie_secret: CookieSecret::generate(),
            epoch: now,
            config,
            players: HashMap::new(),
            by_key: HashMap::new(),
            tick: 0,
            next_tick: now,
            stats: Stats::default(),
            verbose: false,
        })
    }

    pub fn local_addr(&self) -> io::Result<SocketAddr> {
        self.socket.local_addr()
    }

    pub fn player_count(&self) -> usize {
        self.players.len()
    }

    fn clock_ms(&self) -> u32 {
        (self.epoch.elapsed().as_millis() as u32).wrapping_add(1)
    }

    fn cookie_time(&self) -> u32 {
        self.epoch.elapsed().as_secs() as u32
    }

    /// Runs until `stop` is set.
    pub fn run(&mut self, stop: &AtomicBool) {
        while !stop.load(Ordering::Relaxed) {
            self.step();
        }
    }

    /// One tick: receives until the tick is due, then runs it.
    pub fn step(&mut self) {
        let mut buffer = [0u8; MAX_DATAGRAM + 1];
        loop {
            let now = Instant::now();
            if now >= self.next_tick {
                break;
            }
            // a read timeout of zero means "block for ever": never ask for less than a millisecond
            let wait = (self.next_tick - now).max(Duration::from_millis(1));
            if self.socket.set_read_timeout(Some(wait)).is_err() {
                break;
            }
            match self.socket.recv_from(&mut buffer) {
                Ok((length, from)) => {
                    self.stats.datagrams_in += 1;
                    self.stats.bytes_in += length as u64;
                    if length <= MAX_DATAGRAM {
                        self.receive(Instant::now(), from, &buffer[..length]);
                    }
                }
                Err(error)
                    if matches!(
                        error.kind(),
                        io::ErrorKind::WouldBlock | io::ErrorKind::TimedOut
                    ) => {}
                Err(_) => {} // an ICMP error from a client that has gone: its timeout handles it
            }
        }
        let started = Instant::now();
        self.run_tick(started);
        let took = started.elapsed();
        self.stats.ticks += 1;
        self.stats.tick_total += took;
        self.stats.tick_max = self.stats.tick_max.max(took);
        let interval = Duration::from_secs(1) / TICK_RATE;
        self.next_tick += interval;
        if self.next_tick < started {
            self.next_tick = started + interval; // fell behind: don't run ticks back to back to catch up
        }
    }

    fn send(&mut self, to: SocketAddr, datagram: &[u8]) {
        if self.socket.send_to(datagram, to).is_ok() {
            self.stats.datagrams_out += 1;
            self.stats.bytes_out += datagram.len() as u64;
        }
    }

    fn receive(&mut self, now: Instant, from: SocketAddr, datagram: &[u8]) {
        match datagram.first() {
            Some(&packet::HELLO) => self.receive_hello(from, datagram),
            Some(&packet::CONNECT) => self.receive_connect(now, from, datagram),
            Some(&packet::DATA) => self.receive_data(now, from, datagram),
            _ => self.stats.handshakes_ignored += 1,
        }
    }

    /// Answers with a cookie and keeps nothing. Only a full-size hello is answered, so the reply is never bigger
    /// than what asked for it.
    fn receive_hello(&mut self, from: SocketAddr, datagram: &[u8]) {
        let Some(hello) = handshake::parse_hello(datagram) else {
            self.stats.handshakes_ignored += 1;
            return;
        };
        if hello.version != PROTOCOL_VERSION {
            self.stats.connections_rejected += 1;
            self.send(from, &handshake::build_reject(reject::VERSION));
            return;
        }
        let time = self.cookie_time();
        let cookie =
            self.cookie_secret
                .make(from.to_string().as_bytes(), &hello.client_public, time);
        let reply = handshake::build_cookie(&Cookie {
            server_public: self.keys.public,
            time,
            cookie,
        });
        self.send(from, &reply);
    }

    fn receive_connect(&mut self, now: Instant, from: SocketAddr, datagram: &[u8]) {
        let Some(connect) = handshake::parse_connect(datagram) else {
            self.stats.handshakes_ignored += 1;
            return;
        };
        // the cookie first: it costs one hash, and proves the sender receives at this address
        let age = self.cookie_time().wrapping_sub(connect.time);
        let cookie_holds = age <= COOKIE_LIFETIME
            && self.cookie_secret.check(
                from.to_string().as_bytes(),
                &connect.client_public,
                connect.time,
                &connect.cookie,
            );
        if !cookie_holds {
            self.stats.handshakes_ignored += 1;
            return;
        }
        let keys = derive_session_keys(
            &self.keys,
            &connect.client_public,
            &connect.client_public,
            &self.keys.public,
        );
        let Some(keys) = keys else {
            self.stats.handshakes_ignored += 1;
            return;
        };
        let cipher = Cipher::new(&keys, Direction::ServerToClient);
        let Some(name) = connect.open(&cipher) else {
            self.stats.handshakes_ignored += 1;
            return;
        };

        // the accept was lost and the client asks again: the same answer, no second player
        if let Some(&connection_id) = self.by_key.get(&connect.client_public) {
            self.send(from, &handshake::build_accept(connection_id, &cipher));
            return;
        }
        if self.players.len() >= self.config.max_players {
            self.stats.connections_rejected += 1;
            self.send(from, &handshake::build_reject(reject::FULL));
            return;
        }

        let mut connection_id = sao_core::crypto::random_u32();
        while connection_id == 0 || self.players.contains_key(&connection_id) {
            connection_id = sao_core::crypto::random_u32();
        }
        let id = self.free_player_id();
        let name = clean_name(&name);
        let mut connection = Connection::new(connection_id, &keys, Direction::ServerToClient, now);
        connection.queue_reliable(&Message::Welcome {
            player_id: id,
            tick_rate: TICK_RATE as u8,
        });
        for other in self.players.values_mut() {
            connection.queue_reliable(&Message::Joined {
                player_id: other.id,
                name: other.name.clone(),
            });
            other.connection.queue_reliable(&Message::Joined {
                player_id: id,
                name: name.clone(),
            });
        }
        if self.verbose {
            println!(
                "server: {name} joined as player {id} from {from} ({} on)",
                self.players.len() + 1
            );
        }
        self.players.insert(
            connection_id,
            Player {
                id,
                name,
                address: from,
                public_key: connect.client_public,
                connection,
                sample: None,
                violations: 0,
                states_this_second: 0,
                second_started: now,
                last_sent: Vec::new(),
            },
        );
        self.by_key.insert(connect.client_public, connection_id);
        self.stats.connections_accepted += 1;
        self.send(from, &handshake::build_accept(connection_id, &cipher));
    }

    fn free_player_id(&self) -> u16 {
        let mut used: Vec<u16> = self.players.values().map(|player| player.id).collect();
        used.sort_unstable();
        let mut id = 1;
        for taken in used {
            if taken == id {
                id += 1;
            }
        }
        id
    }

    fn receive_data(&mut self, now: Instant, from: SocketAddr, datagram: &[u8]) {
        let clock = self.clock_ms();
        let Some((connection_id, _)) = peek_data_header(datagram) else {
            self.stats.unknown_connection += 1;
            return;
        };
        let Some(player) = self.players.get_mut(&connection_id) else {
            self.stats.unknown_connection += 1;
            return;
        };
        let messages = match player.connection.open_datagram(now, clock, datagram) {
            Ok(messages) => messages,
            Err(OpenError::Replayed) => {
                self.stats.replayed += 1;
                return;
            }
            Err(OpenError::Forged) | Err(OpenError::NotOurs) => {
                self.stats.forged += 1;
                return;
            }
            Err(OpenError::Malformed(_)) => {
                // authentic and unparseable: this client is broken or hostile
                self.stats.malformed += 1;
                self.remove_player(connection_id, "sent a datagram that doesn't parse");
                return;
            }
        };
        // authentic, so the client is where this came from now (a phone changing network keeps its connection)
        player.address = from;

        if now.duration_since(player.second_started) >= Duration::from_secs(1) {
            player.second_started = now;
            player.states_this_second = 0;
        }
        for message in messages {
            let violation = match message {
                Message::State(state) => {
                    player.states_this_second += 1;
                    if player.states_this_second > self.config.max_states_per_second {
                        Some(Violation::TooManyMessages)
                    } else {
                        match check_state(&self.config, player.sample.as_ref(), &state, now) {
                            Ok(()) => {
                                player.sample = Some((state, clock, now));
                                None
                            }
                            Err(violation) => Some(violation),
                        }
                    }
                }
                _ => Some(Violation::NotAClientMessage),
            };
            if let Some(violation) = violation {
                self.stats.count(violation);
                player.violations += 1;
                if self.verbose && (player.violations <= 3 || player.violations % 100 == 0) {
                    println!(
                        "server: player {} ({}): {violation:?}, {} so far",
                        player.id, player.name, player.violations
                    );
                }
            }
        }
    }

    fn remove_player(&mut self, connection_id: u32, why: &str) {
        let Some(player) = self.players.remove(&connection_id) else {
            return;
        };
        self.by_key.remove(&player.public_key);
        if self.verbose {
            println!(
                "server: player {} ({}) left: {why} ({} on)",
                player.id,
                player.name,
                self.players.len()
            );
        }
        for other in self.players.values_mut() {
            other.connection.queue_reliable(&Message::Left {
                player_id: player.id,
            });
            if let Some(sent) = other.last_sent.get_mut(player.id as usize) {
                *sent = 0;
            }
        }
    }

    fn run_tick(&mut self, now: Instant) {
        self.tick += 1;
        let gone: Vec<(u32, &str)> = self
            .players
            .iter()
            .filter_map(|(&connection_id, player)| {
                if now.duration_since(player.connection.last_received) >= self.config.timeout {
                    Some((connection_id, "timed out"))
                } else if player.connection.unacked_count() > MAX_UNACKED {
                    Some((connection_id, "stopped acknowledging"))
                } else {
                    None
                }
            })
            .collect();
        for (connection_id, why) in gone {
            self.remove_player(connection_id, why);
        }

        // everybody's last sample, once, for every client's choice below
        let samples: Vec<SnapshotEntry> = self
            .players
            .values()
            .filter_map(|player| {
                player.sample.map(|(state, time_ms, _)| SnapshotEntry {
                    player_id: player.id,
                    time_ms,
                    state,
                })
            })
            .collect();

        let clock = self.clock_ms();
        let tick = self.tick;
        let budget = self.config.snapshot_budget;
        let priority_distance = self.config.priority_distance;
        let mut outgoing: Vec<(SocketAddr, Vec<u8>)> = Vec::with_capacity(self.players.len());
        let mut ranked: Vec<(f32, usize)> = Vec::with_capacity(samples.len());
        for player in self.players.values_mut() {
            let own_position = player.sample.map(|(state, _, _)| state.position);
            ranked.clear();
            for (index, entry) in samples.iter().enumerate() {
                if entry.player_id == player.id {
                    continue;
                }
                // priority grows with the ticks since this one was last sent, and shrinks with distance
                let waited = tick
                    - player
                        .last_sent
                        .get(entry.player_id as usize)
                        .copied()
                        .unwrap_or(0);
                let far =
                    own_position.map_or(0.0, |position| distance(&position, &entry.state.position));
                ranked.push((waited as f32 / (1.0 + far / priority_distance), index));
            }
            let last_sent = &mut player.last_sent;
            let datagram = player.connection.build_datagram(now, clock, |space| {
                let room = space.min(budget).saturating_sub(SNAPSHOT_HEADER_LENGTH);
                // as many as could fit if all were the shortest, the most urgent first; then those that do fit
                let most = (room / SnapshotEntry::WIRE_LENGTH)
                    .min(ranked.len())
                    .min(MAX_SNAPSHOT_ENTRIES);
                if most == 0 {
                    return Vec::new();
                }
                if most < ranked.len() {
                    ranked.select_nth_unstable_by(most - 1, |a, b| b.0.total_cmp(&a.0));
                }
                ranked[..most].sort_unstable_by(|a, b| b.0.total_cmp(&a.0));
                let mut used = 0;
                let entries: Vec<SnapshotEntry> = ranked[..most]
                    .iter()
                    .take_while(|&&(_, index)| {
                        used += samples[index].wire_length();
                        used <= room
                    })
                    .map(|&(_, index)| {
                        let id = samples[index].player_id as usize;
                        if last_sent.len() <= id {
                            last_sent.resize(id + 1, 0);
                        }
                        last_sent[id] = tick;
                        samples[index]
                    })
                    .collect();
                vec![Message::Snapshot(entries)]
            });
            outgoing.push((player.address, datagram));
        }
        for (address, datagram) in outgoing {
            self.send(address, &datagram);
        }
    }
}
