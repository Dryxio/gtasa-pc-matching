//! The client side of a connection, with no game attached: the game's module drives it through `ffi.rs`, and the
//! test bots drive it directly. It never blocks: `update` is called once a frame.

use std::collections::BTreeMap;
use std::io;
use std::net::{ToSocketAddrs, UdpSocket};
use std::time::{Duration, Instant};

use crate::conn::{Connection, OpenError};
use crate::crypto::{derive_session_keys, Cipher, Direction, KeyPair, SessionKeys};
use crate::handshake::{self, Cookie};
use crate::proto::{clean_name, Message, PlayerState, MAX_DATAGRAM, TICK_RATE, TIMEOUT_MS};

const HANDSHAKE_RESEND: Duration = Duration::from_millis(500);

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Status {
    Connecting,
    Connected,
    /// the server answered nothing, or stopped answering
    TimedOut,
    /// the server refused, with `proto::reject`'s reason
    Rejected(u8),
    /// the server sent something that doesn't parse
    ProtocolError,
}

/// Another player, as the server last told this client.
#[derive(Clone, Debug)]
pub struct Remote {
    pub id: u16,
    pub name: String,
    /// its last sample and the server's time for it; `None` until one comes
    pub sample: Option<(PlayerState, u32)>,
}

enum Stage {
    Hello,
    Connect { cookie: Cookie, keys: SessionKeys },
    Connected(Connection),
    Ended,
}

#[derive(Default, Clone, Copy, Debug)]
pub struct ClientStats {
    pub datagrams_sent: u64,
    pub datagrams_received: u64,
    pub bytes_sent: u64,
    pub bytes_received: u64,
    pub snapshots_received: u64,
    pub refused_datagrams: u64,
}

pub struct Client {
    socket: UdpSocket,
    keys: KeyPair,
    name: String,
    stage: Stage,
    status: Status,
    epoch: Instant,
    /// when the first `update` ran: the handshake's timeout counts from there, as a game can load for longer than
    /// the timeout between opening the client and its first frame
    started: Option<Instant>,
    last_handshake_send: Option<Instant>,
    last_data_send: Option<Instant>,
    own_state: Option<PlayerState>,
    player_id: Option<u16>,
    remotes: BTreeMap<u16, Remote>,
    pub stats: ClientStats,
}

impl Client {
    /// Opens a socket to `address` ("host:port"). Nothing is sent until `update`.
    pub fn connect(address: &str, name: &str) -> io::Result<Self> {
        let target = address.to_socket_addrs()?.next().ok_or_else(|| {
            io::Error::new(io::ErrorKind::NotFound, "the address resolves to nothing")
        })?;
        let local = if target.is_ipv4() {
            "0.0.0.0:0"
        } else {
            "[::]:0"
        };
        let socket = UdpSocket::bind(local)?;
        socket.connect(target)?;
        socket.set_nonblocking(true)?;
        let now = Instant::now();
        Ok(Self {
            socket,
            keys: KeyPair::generate(),
            name: clean_name(name),
            stage: Stage::Hello,
            status: Status::Connecting,
            epoch: now,
            started: None,
            last_handshake_send: None,
            last_data_send: None,
            own_state: None,
            player_id: None,
            remotes: BTreeMap::new(),
            stats: ClientStats::default(),
        })
    }

    pub fn status(&self) -> Status {
        self.status
    }

    /// this client's id on the server, once welcomed
    pub fn player_id(&self) -> Option<u16> {
        self.player_id
    }

    pub fn remotes(&self) -> impl Iterator<Item = &Remote> {
        self.remotes.values()
    }

    pub fn remote_count(&self) -> usize {
        self.remotes.len()
    }

    pub fn round_trip_ms(&self) -> Option<f32> {
        match &self.stage {
            Stage::Connected(connection) => connection.round_trip_ms,
            _ => None,
        }
    }

    /// the server's clock now, once measured
    pub fn server_time_ms(&self) -> Option<u32> {
        match &self.stage {
            Stage::Connected(connection) => connection
                .clock_offset_ms
                .map(|offset| (self.clock_ms() as f64 + offset) as i64 as u32),
            _ => None,
        }
    }

    /// The local player's state, sent with the next datagram.
    pub fn set_state(&mut self, state: PlayerState) {
        self.own_state = Some(state);
    }

    fn clock_ms(&self) -> u32 {
        (self.epoch.elapsed().as_millis() as u32).wrapping_add(1)
    }

    fn end(&mut self, status: Status) {
        self.stage = Stage::Ended;
        self.status = status;
    }

    fn send(&mut self, datagram: &[u8]) {
        // a full send buffer or an unreachable server: the datagram is lost, as any datagram can be
        if self.socket.send(datagram).is_ok() {
            self.stats.datagrams_sent += 1;
            self.stats.bytes_sent += datagram.len() as u64;
        }
    }

    /// Receives what has come, and sends what is due. Call it once a frame.
    pub fn update(&mut self) {
        if matches!(self.stage, Stage::Ended) {
            return;
        }
        let now = Instant::now();
        let mut buffer = [0u8; MAX_DATAGRAM + 1];
        loop {
            match self.socket.recv(&mut buffer) {
                Ok(length) if length <= MAX_DATAGRAM => {
                    self.stats.datagrams_received += 1;
                    self.stats.bytes_received += length as u64;
                    self.receive(now, &buffer[..length]);
                    if matches!(self.stage, Stage::Ended) {
                        return;
                    }
                }
                Ok(_) => self.stats.refused_datagrams += 1, // longer than the protocol sends
                Err(error) if error.kind() == io::ErrorKind::WouldBlock => break,
                Err(_) => break, // an ICMP error from an unreachable server: the timeout decides
            }
        }
        self.send_due(now);
    }

    fn receive(&mut self, now: Instant, datagram: &[u8]) {
        match &mut self.stage {
            Stage::Hello => {
                if let Some(cookie) = handshake::parse_cookie(datagram) {
                    let derived = derive_session_keys(
                        &self.keys,
                        &cookie.server_public,
                        &self.keys.public,
                        &cookie.server_public,
                    );
                    match derived {
                        Some(keys) => {
                            self.stage = Stage::Connect { cookie, keys };
                            self.last_handshake_send = None;
                        }
                        None => self.end(Status::ProtocolError),
                    }
                } else if let Some(reason) = handshake::parse_reject(datagram) {
                    self.end(Status::Rejected(reason));
                }
            }
            Stage::Connect { keys, .. } => {
                let cipher = Cipher::new(keys, Direction::ClientToServer);
                if let Some(connection_id) = handshake::parse_accept(datagram, &cipher) {
                    let connection =
                        Connection::new(connection_id, keys, Direction::ClientToServer, now);
                    self.stage = Stage::Connected(connection);
                    self.status = Status::Connected;
                } else if let Some(reason) = handshake::parse_reject(datagram) {
                    self.end(Status::Rejected(reason));
                }
            }
            Stage::Connected(connection) => {
                let clock = (self.epoch.elapsed().as_millis() as u32).wrapping_add(1);
                match connection.open_datagram(now, clock, datagram) {
                    Ok(messages) => {
                        for message in messages {
                            self.handle(message);
                        }
                    }
                    Err(OpenError::Malformed(_)) => self.end(Status::ProtocolError),
                    // a late ACCEPT, a duplicate, or somebody else's datagram: ignored
                    Err(_) => self.stats.refused_datagrams += 1,
                }
            }
            Stage::Ended => {}
        }
    }

    fn handle(&mut self, message: Message) {
        match message {
            Message::Welcome { player_id, .. } => self.player_id = Some(player_id),
            Message::Joined { player_id, name } => {
                self.remotes.insert(
                    player_id,
                    Remote {
                        id: player_id,
                        name,
                        sample: None,
                    },
                );
            }
            Message::Left { player_id } => {
                self.remotes.remove(&player_id);
            }
            Message::Snapshot(entries) => {
                self.stats.snapshots_received += 1;
                for entry in entries {
                    if let Some(remote) = self.remotes.get_mut(&entry.player_id) {
                        // samples can arrive out of order: keep the newest
                        let newer = remote.sample.map_or(true, |(_, time)| {
                            entry.time_ms.wrapping_sub(time) < u32::MAX / 2
                        });
                        if newer {
                            remote.sample = Some((entry.state, entry.time_ms));
                        }
                    }
                }
            }
            // a client doesn't receive these
            Message::State(_) => {}
        }
    }

    fn send_due(&mut self, now: Instant) {
        let handshake_due = self
            .last_handshake_send
            .map_or(true, |sent| now.duration_since(sent) >= HANDSHAKE_RESEND);
        let timed_out = Duration::from_millis(TIMEOUT_MS);
        let started = *self.started.get_or_insert(now);
        match &mut self.stage {
            Stage::Hello | Stage::Connect { .. } if now.duration_since(started) >= timed_out => {
                self.end(Status::TimedOut);
            }
            Stage::Hello => {
                if handshake_due {
                    let datagram = handshake::build_hello(&self.keys.public);
                    self.last_handshake_send = Some(now);
                    self.send(&datagram);
                }
            }
            Stage::Connect { cookie, keys } => {
                if handshake_due {
                    let cipher = Cipher::new(keys, Direction::ClientToServer);
                    let datagram = handshake::build_connect(
                        &self.keys.public,
                        cookie.time,
                        &cookie.cookie,
                        &cipher,
                        &self.name,
                    );
                    self.last_handshake_send = Some(now);
                    self.send(&datagram);
                }
            }
            Stage::Connected(connection) => {
                if now.duration_since(connection.last_received) >= timed_out {
                    self.end(Status::TimedOut);
                    return;
                }
                let interval = Duration::from_secs(1) / TICK_RATE;
                // a little early rather than a frame late: frames don't fall on the interval
                let due = self.last_data_send.map_or(true, |sent| {
                    now.duration_since(sent) + interval / 8 >= interval
                });
                if due {
                    let clock = (self.epoch.elapsed().as_millis() as u32).wrapping_add(1);
                    let state = self.own_state;
                    let datagram = connection.build_datagram(now, clock, |_| {
                        state.map(Message::State).into_iter().collect()
                    });
                    self.last_data_send = Some(now);
                    self.send(&datagram);
                }
            }
            Stage::Ended => {}
        }
    }
}
