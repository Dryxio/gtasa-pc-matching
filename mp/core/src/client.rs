//! The client side of a connection, with no game attached: the game's module drives it through `ffi.rs`, and the
//! test bots drive it directly. It never blocks: `update` is called once a frame.

use std::collections::{BTreeMap, VecDeque};
use std::io;
use std::net::{ToSocketAddrs, UdpSocket};
use std::time::{Duration, Instant};

use crate::conn::{Connection, OpenError};
use crate::crypto::{derive_session_keys, Cipher, Direction, KeyPair, SessionKeys};
use crate::handshake::{self, Cookie};
use crate::proto::{
    clean_name, Message, PlayerState, VehicleState, MAX_DATAGRAM, MAX_VEHICLE_ENTRIES, TICK_RATE,
    TIMEOUT_MS,
};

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
    /// what it looks like: a ped's model
    pub skin: u16,
    /// what it goes through (`proto::collisions`' bits)
    pub collisions: u8,
    /// its last sample and the server's time for it; `None` until one comes
    pub sample: Option<(PlayerState, u32)>,
    /// what the server last said it is at
    pub pose: Pose,
    /// where it is on the map, as last said for the players too far to be shown, and when
    pub far: Option<([f32; 2], Instant)>,
}

/// What a player is at because the server said so (`Message::Pose`), and how many times it was said: each is
/// played once.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Pose {
    pub action: u8,
    pub flags: u8,
    pub library: String,
    pub name: String,
    pub serial: u16,
}

/// A vehicle another game simulates (or nobody's), as the server last told this client.
#[derive(Clone, Copy, Debug)]
pub struct RemoteVehicle {
    pub id: u32,
    pub model: u16,
    /// the player whose game simulates it, 0 for nobody's
    pub owner: u16,
    /// its last sample and the server's time for it
    pub state: VehicleState,
    pub time_ms: u32,
}

/// What the server decided about vehicles, for the game to act on: read with `Client::poll_event`.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum VehicleEvent {
    /// the vehicle registered as `token` is `vehicle_id`, and this client's to simulate
    Registered { token: u32, vehicle_id: u32 },
    /// this client simulates the vehicle from now on (`mine`), or no longer does
    Owner { vehicle_id: u32, mine: bool },
    /// the vehicle is no longer one of the world's
    Gone { vehicle_id: u32 },
    /// the seat the player took or asked for isn't its
    SeatRefused { vehicle_id: u32 },
    /// the vehicle's doors are locked for this player, or no longer
    Locked { vehicle_id: u32, locked: bool },
}

/// What the server decided about players' lives, for the game to act on: read with `Client::poll_player_event`.
#[derive(Clone, Debug, PartialEq)]
pub enum PlayerEvent {
    /// this client's player is put there, with that health and those weapons (the game's number, the ammunition)
    /// (`placed` false: the server has no place for it, the position is its own and it stays where it is)
    Spawn {
        placed: bool,
        position: [f32; 3],
        heading: f32,
        health: u8,
        armour: u8,
        weapons: Vec<(u8, u16)>,
    },
    /// another player threw or launched this, there and moving so (a second's); with the detonator as `weapon`,
    /// its charges go off
    Projectile {
        player_id: u16,
        weapon: u8,
        position: [f32; 3],
        velocity: [f32; 3],
    },
    /// what another player threw went off there, in its game
    Blast {
        player_id: u16,
        weapon: u8,
        position: [f32; 3],
    },
    /// another player's bullet or blast hit a vehicle this client's game simulates, and takes `damage` from it
    VehicleHit {
        vehicle_id: u32,
        player_id: u16,
        weapon: u8,
        part: u8,
        damage: u16,
        place: [f32; 3],
    },
    /// a vehicle this client's game simulates crashed with another player's `by`, and that player's game says
    /// what the crash did to it at `time` on the server's clock: its first blow (`part` 0) changed its speed by
    /// `push` and its turn by `spin`; the crash left it (`part` 1) at `place`, turned as `rotation`, moving at
    /// `push` and turning at `spin`
    VehicleCrash {
        vehicle_id: u32,
        by: u32,
        time: u32,
        part: u8,
        place: [f32; 3],
        rotation: [f32; 4],
        push: [f32; 3],
        spin: [f32; 3],
    },
    /// this client's player is given a vehicle of that model there, at its wheel (0: the one it was given goes)
    Mount {
        model: u16,
        position: [f32; 3],
        heading: f32,
        colours: [u8; 2],
    },
    /// this client's player is held where it is, or let go, from `at` on the server's clock (0: now)
    Hold { on: bool, at: u32 },
    /// what this client's player can't do for now (`proto::controls`' bits)
    Controls { off: u8 },
    /// where this client's game looks from (`proto::camera`'s modes)
    Camera {
        mode: u8,
        position: [f32; 3],
        look_at: [f32; 3],
        target: u16,
        fov: f32,
        ms: u16,
    },
    /// this client's screen goes to a colour or comes back from it
    CameraFade { out: bool, ms: u16, colour: [u8; 3] },
    /// somebody of the gamemode's that stands there for this client (`model` 0: taken away; `proto::actor`)
    Actor {
        id: u8,
        model: u16,
        position: [f32; 3],
        heading: f32,
        flags: u8,
    },
    /// whether this client's game makes its own people and its own traffic
    Population { peds: bool, vehicles: bool },
    /// a mark of the world's for this client (`proto::mark`)
    Mark {
        id: u8,
        kind: u8,
        position: [f32; 3],
        toward: [f32; 3],
        size: f32,
    },
    /// this client's player's health is now this, by `by`'s `weapon` (0 for nobody's)
    Health {
        health: u8,
        armour: u8,
        by: u16,
        weapon: u8,
        part: u8,
    },
    /// a player died (this client's too), by `killer`'s `weapon` (0 for nobody's)
    Death {
        player_id: u16,
        killer: u16,
        weapon: u8,
    },
    /// `killer` takes a knife to `victim` from behind (either can be this client's player)
    Stealth { killer: u16, victim: u16 },
}

/// A vehicle this client simulates: what the game last said of it, and what was last sent.
#[derive(Default)]
struct OwnedVehicle {
    state: Option<VehicleState>,
    sent: Option<(VehicleState, Instant)>,
}

/// a vehicle that hasn't changed is still sent this often, for those who come near it
const RESTING_VEHICLE_INTERVAL: Duration = Duration::from_secs(1);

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
    /// who the player is, from one connection to the next and one server to another (crypto::load_identity)
    identity: Option<KeyPair>,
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
    /// what this client's player looks like, as the server has it
    own_skin: u16,
    own_collisions: u8,
    /// how vehicles handle, as the server said and the game hasn't taken yet: a model (0: the one driven) and
    /// its fields
    handlings: VecDeque<(u16, Vec<(u8, u32)>)>,
    own_pose: Pose,
    /// the world's clock and weather as the server last said, until taken
    world: Option<(u8, u8, u8)>,
    /// the scores as last sent: how many players are on, and the rows
    scores: (u16, Vec<crate::proto::ScoreRow>),
    vehicles: BTreeMap<u32, RemoteVehicle>,
    owned: BTreeMap<u32, OwnedVehicle>,
    events: VecDeque<VehicleEvent>,
    player_events: VecDeque<PlayerEvent>,
    chat: VecDeque<(u16, String)>,
    /// the gamemode's display scripts as their parts come, and what is ready for the game: a script whole (kind 1),
    /// something told to the scripts (2), or all of them forgotten (0)
    script_parts: std::collections::HashMap<String, Vec<Option<Vec<u8>>>>,
    /// the ghosts being received, by their number, and those whole, not taken yet: number, model, when its time 0
    /// is on the server's clock, its frames (none: it goes)
    ghost_parts: std::collections::HashMap<u8, Vec<Option<Vec<u8>>>>,
    ghosts: VecDeque<(u8, u16, u32, Vec<u8>)>,
    scripts: VecDeque<(u8, String, Vec<u8>)>,
    /// reliable messages asked for before the connection was up
    waiting: Vec<Message>,
    pub stats: ClientStats,
}

impl Client {
    /// Opens a socket to `address` ("host:port"). Nothing is sent until `update`.
    pub fn connect(address: &str, name: &str) -> io::Result<Self> {
        Self::connect_as(address, name, None)
    }

    /// As `connect`, as the player `identity` is: the server knows it by that key whatever its name.
    pub fn connect_as(address: &str, name: &str, identity: Option<KeyPair>) -> io::Result<Self> {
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
            identity,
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
            own_skin: 0,
            own_collisions: 0,
            handlings: VecDeque::new(),
            own_pose: Pose::default(),
            world: None,
            scores: (0, Vec::new()),
            vehicles: BTreeMap::new(),
            owned: BTreeMap::new(),
            events: VecDeque::new(),
            player_events: VecDeque::new(),
            chat: VecDeque::new(),
            script_parts: Default::default(),
            ghost_parts: Default::default(),
            ghosts: VecDeque::new(),
            scripts: VecDeque::new(),
            waiting: Vec::new(),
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

    /// The vehicles other games simulate, as last heard.
    pub fn vehicles(&self) -> impl Iterator<Item = &RemoteVehicle> {
        self.vehicles.values()
    }

    pub fn vehicle_count(&self) -> usize {
        self.vehicles.len()
    }

    /// Whether this client simulates the vehicle.
    pub fn owns_vehicle(&self, vehicle_id: u32) -> bool {
        self.owned.contains_key(&vehicle_id)
    }

    /// The next thing the server decided about vehicles, oldest first.
    pub fn poll_event(&mut self) -> Option<VehicleEvent> {
        self.events.pop_front()
    }

    /// The next thing the server decided about players' lives, oldest first.
    pub fn poll_player_event(&mut self) -> Option<PlayerEvent> {
        self.player_events.pop_front()
    }

    /// Tells the server a bullet of this client's player hit `target` in its game.
    /// `part` is where on its body, as the game numbers them (0: not known).
    pub fn hit(&mut self, target: u16, weapon: u8, part: u8) {
        self.send_reliable(Message::Hit {
            target,
            weapon,
            part,
        });
    }

    /// Tells the server a bullet or a blast of this client's player hit a vehicle another game simulates, at
    /// `place` in the world, on `part` as the game numbers a vehicle's.
    pub fn vehicle_hit(&mut self, vehicle_id: u32, weapon: u8, part: u8, place: [f32; 3]) {
        self.send_reliable(Message::VehicleHit {
            vehicle_id,
            player_id: 0,
            weapon,
            part,
            damage: 0,
            place,
        });
    }

    /// Tells the server this client's vehicle `by` crashed, in its game, with `vehicle_id` that another game
    /// simulates, and what that did to it: its speed changed by `push`, its turn by `spin`.
    /// `part` 0 is the crash's first blow, at `time` on the server's clock; 1 how the crash left it: there at
    /// `place`, turned as `rotation`, moving at `push` and turning at `spin`.
    #[allow(clippy::too_many_arguments)]
    pub fn vehicle_crash(
        &mut self,
        vehicle_id: u32,
        by: u32,
        time: u32,
        part: u8,
        place: [f32; 3],
        rotation: [f32; 4],
        push: [f32; 3],
        spin: [f32; 3],
    ) {
        self.send_reliable(Message::VehicleCrash {
            vehicle_id,
            by,
            time,
            part,
            place,
            rotation,
            push,
            spin,
        });
    }

    /// Tells the server what is hurting this client's player in its own game (fire, gas) is `by`'s.
    pub fn hurt(&mut self, by: u16, weapon: u8) {
        self.send_reliable(Message::Hurt { by, weapon });
    }

    /// Says a line in the chat: the server passes it on to everybody, this client included.
    pub fn chat(&mut self, text: &str) {
        let text = crate::proto::clean_chat(text);
        if !text.is_empty() {
            self.send_reliable(Message::Chat { player_id: 0, text });
        }
    }

    /// The next ghost that came whole: its number, its model, when its time 0 is on the server's clock, and its
    /// frames (`proto::GHOST_FRAME` bytes each); no frames: the ghost of that number goes.
    pub fn poll_ghost(&mut self) -> Option<(u8, u16, u32, Vec<u8>)> {
        self.ghosts.pop_front()
    }

    /// Says something to the gamemode, from one of its display scripts: a name and what it says (JSON).
    pub fn signal(&mut self, name: &str, data: &[u8]) {
        if !name.is_empty() && name.len() <= 60 && data.len() <= crate::proto::MAX_SCRIPT_PART {
            self.send_reliable(Message::Signal {
                name: name.to_string(),
                data: data.to_vec(),
            });
        }
    }

    /// Asks the server for this client's player to look like that (a ped's model).
    pub fn set_skin(&mut self, skin: u16) {
        self.send_reliable(Message::Skin { player_id: 0, skin });
    }

    /// What the server last said this client's player is at.
    pub fn own_pose(&self) -> &Pose {
        &self.own_pose
    }

    /// This client's player ended what it was at by itself.
    pub fn end_pose(&mut self) {
        self.send_reliable(Message::Pose {
            player_id: 0,
            action: 0,
            flags: 0,
            library: String::new(),
            name: String::new(),
        });
    }

    /// This client's player takes a knife to `victim` from behind, in its game.
    pub fn stealth(&mut self, victim: u16) {
        self.send_reliable(Message::Stealth { killer: 0, victim });
    }

    /// What this client's player looks like, as the server has it.
    pub fn own_skin(&self) -> u16 {
        self.own_skin
    }

    /// The next handling the server said: a model (0: the vehicle this client's player drives) and what differs
    /// from the game's own (`proto::handling`'s numbers, each with its value's bits).
    pub fn poll_handling(&mut self) -> Option<(u16, Vec<(u8, u32)>)> {
        self.handlings.pop_front()
    }

    /// What this client's player goes through, as the server says (`proto::collisions`' bits).
    pub fn own_collisions(&self) -> u8 {
        self.own_collisions
    }

    /// The world's clock (hour, minute) and weather, when the server has said them since this was last asked.
    pub fn take_world(&mut self) -> Option<(u8, u8, u8)> {
        self.world.take()
    }

    /// Asks the server for the scores, which `scores` then has.
    pub fn ask_scores(&mut self) {
        self.send_reliable(Message::ScoresAsk);
    }

    /// The scores as the server last sent them: how many players are on, and the first of them.
    pub fn scores(&self) -> (u16, &[crate::proto::ScoreRow]) {
        (self.scores.0, &self.scores.1)
    }

    /// The next thing about the gamemode's display scripts: 0, every script is forgotten; 1, a script by its name
    /// and its text; 2, something told to the scripts, by its name and what it says (JSON).
    pub fn poll_script(&mut self) -> Option<(u8, String, Vec<u8>)> {
        self.scripts.pop_front()
    }

    /// The next line of chat the server passed on: who said it (this client's own id for its own) and the line.
    pub fn poll_chat(&mut self) -> Option<(u16, String)> {
        self.chat.pop_front()
    }

    /// The name of a player this client knows of (its own too).
    pub fn name_of(&self, player_id: u16) -> Option<&str> {
        if self.player_id == Some(player_id) {
            return Some(&self.name);
        }
        self.remotes
            .get(&player_id)
            .map(|remote| remote.name.as_str())
    }

    /// The client's player threw or launched this in its game (or, with the detonator, set its charges off).
    pub fn projectile(&mut self, weapon: u8, position: [f32; 3], velocity: [f32; 3]) {
        self.send_reliable(Message::Projectile {
            player_id: 0,
            weapon,
            position,
            velocity,
        });
    }

    /// What the client's player threw went off there, in its game.
    pub fn blast(&mut self, weapon: u8, position: [f32; 3]) {
        self.send_reliable(Message::Blast {
            player_id: 0,
            weapon,
            position,
        });
    }

    fn send_reliable(&mut self, message: Message) {
        match &mut self.stage {
            Stage::Connected(connection) => connection.queue_reliable(&message),
            Stage::Ended => {}
            _ => self.waiting.push(message),
        }
    }

    /// Asks the server to make a vehicle of this game one of the world's. The answer comes as
    /// `VehicleEvent::Registered` with the same `token`.
    pub fn register_vehicle(&mut self, token: u32, model: u16, state: VehicleState) {
        self.send_reliable(Message::VehicleRegister {
            token,
            model,
            state,
        });
    }

    /// Where a vehicle this client simulates is now, sent with the next datagram. Ignored for a vehicle that
    /// isn't this client's.
    pub fn set_vehicle(&mut self, vehicle_id: u32, state: VehicleState) {
        if let Some(owned) = self.owned.get_mut(&vehicle_id) {
            owned.state = Some(state);
        }
    }

    /// The game no longer has a vehicle this client simulated.
    pub fn drop_vehicle(&mut self, vehicle_id: u32) {
        if self.owned.remove(&vehicle_id).is_some() {
            self.send_reliable(Message::VehicleGone { vehicle_id });
        }
    }

    /// The driver asks for its vehicle's doors to be locked, or not: `VehicleEvent::Locked` is the answer, for
    /// the players it is locked for.
    pub fn lock_vehicle(&mut self, vehicle_id: u32, locked: bool) {
        self.send_reliable(Message::VehicleLock { vehicle_id, locked });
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
                    let mut connection =
                        Connection::new(connection_id, keys, Direction::ClientToServer, now);
                    for message in self.waiting.drain(..) {
                        connection.queue_reliable(&message);
                    }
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
            Message::Skin { player_id, skin } => {
                if self.player_id == Some(player_id) {
                    self.own_skin = skin;
                } else if let Some(remote) = self.remotes.get_mut(&player_id) {
                    remote.skin = skin;
                }
            }
            Message::Scores { total, rows } => self.scores = (total, rows),
            Message::World {
                hour,
                minute,
                weather,
            } => self.world = Some((hour, minute, weather)),
            Message::Joined {
                player_id,
                name,
                skin,
            } => {
                self.remotes.insert(
                    player_id,
                    Remote {
                        id: player_id,
                        name,
                        skin,
                        collisions: 0,
                        sample: None,
                        pose: Pose::default(),
                        far: None,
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
            Message::VehicleSnapshot(entries) => {
                for entry in entries {
                    // the reliable lane says whose a vehicle is: a sample that crossed a change of hands is
                    // dropped
                    if self.owned.contains_key(&entry.vehicle_id) {
                        continue;
                    }
                    let newer = self.vehicles.get(&entry.vehicle_id).map_or(true, |known| {
                        entry.time_ms.wrapping_sub(known.time_ms) < u32::MAX / 2
                    });
                    if newer {
                        self.vehicles.insert(
                            entry.vehicle_id,
                            RemoteVehicle {
                                id: entry.vehicle_id,
                                model: entry.model,
                                owner: entry.owner,
                                state: entry.state,
                                time_ms: entry.time_ms,
                            },
                        );
                    }
                }
            }
            Message::VehicleRegistered { token, vehicle_id } => {
                self.owned.insert(vehicle_id, OwnedVehicle::default());
                self.vehicles.remove(&vehicle_id);
                self.events
                    .push_back(VehicleEvent::Registered { token, vehicle_id });
            }
            Message::VehicleOwner { vehicle_id, owner } => {
                let mine = Some(owner) == self.player_id;
                if mine {
                    self.owned.entry(vehicle_id).or_default();
                    self.vehicles.remove(&vehicle_id);
                } else {
                    self.owned.remove(&vehicle_id);
                }
                self.events
                    .push_back(VehicleEvent::Owner { vehicle_id, mine });
            }
            Message::VehicleGone { vehicle_id } => {
                self.owned.remove(&vehicle_id);
                self.vehicles.remove(&vehicle_id);
                self.events.push_back(VehicleEvent::Gone { vehicle_id });
            }
            Message::SeatRefused { vehicle_id } => {
                self.events
                    .push_back(VehicleEvent::SeatRefused { vehicle_id });
            }
            Message::VehicleLock { vehicle_id, locked } => {
                self.events
                    .push_back(VehicleEvent::Locked { vehicle_id, locked });
            }
            Message::Spawn {
                placed,
                position,
                heading,
                health,
                armour,
                weapons,
            } => self.player_events.push_back(PlayerEvent::Spawn {
                placed,
                position,
                heading,
                health,
                armour,
                weapons,
            }),
            Message::Health {
                health,
                armour,
                by,
                weapon,
                part,
            } => self.player_events.push_back(PlayerEvent::Health {
                health,
                armour,
                by,
                weapon,
                part,
            }),
            Message::Projectile {
                player_id,
                weapon,
                position,
                velocity,
            } => self.player_events.push_back(PlayerEvent::Projectile {
                player_id,
                weapon,
                position,
                velocity,
            }),
            Message::VehicleHit {
                vehicle_id,
                player_id,
                weapon,
                part,
                damage,
                place,
            } => self.player_events.push_back(PlayerEvent::VehicleHit {
                vehicle_id,
                player_id,
                weapon,
                part,
                damage,
                place,
            }),
            Message::VehicleCrash {
                vehicle_id,
                by,
                time,
                part,
                place,
                rotation,
                push,
                spin,
            } => self.player_events.push_back(PlayerEvent::VehicleCrash {
                vehicle_id,
                by,
                time,
                part,
                place,
                rotation,
                push,
                spin,
            }),
            Message::Blast {
                player_id,
                weapon,
                position,
            } => self.player_events.push_back(PlayerEvent::Blast {
                player_id,
                weapon,
                position,
            }),
            Message::Death {
                player_id,
                killer,
                weapon,
            } => self.player_events.push_back(PlayerEvent::Death {
                player_id,
                killer,
                weapon,
            }),
            Message::Pose {
                player_id,
                action,
                flags,
                library,
                name,
            } => {
                let pose = if self.player_id == Some(player_id) {
                    Some(&mut self.own_pose)
                } else {
                    self.remotes
                        .get_mut(&player_id)
                        .map(|remote| &mut remote.pose)
                };
                if let Some(pose) = pose {
                    *pose = Pose {
                        action,
                        flags,
                        library,
                        name,
                        serial: pose.serial.wrapping_add(1),
                    };
                }
            }
            Message::Stealth { killer, victim } => {
                self.player_events
                    .push_back(PlayerEvent::Stealth { killer, victim });
            }
            Message::Script {
                name,
                part,
                parts,
                bytes,
            } => {
                if parts == 0 {
                    self.script_parts.clear();
                    self.scripts.push_back((0, String::new(), Vec::new()));
                } else {
                    let known = self.script_parts.entry(name.clone()).or_default();
                    if known.len() != parts as usize {
                        *known = vec![None; parts as usize];
                    }
                    known[part as usize] = Some(bytes);
                    if known.iter().all(Option::is_some) {
                        let whole = known.drain(..).flatten().flatten().collect();
                        self.script_parts.remove(&name);
                        self.scripts.push_back((1, name, whole));
                    }
                }
            }
            Message::Ghost {
                id,
                model,
                start_at,
                part,
                parts,
                bytes,
            } => {
                if parts == 0 {
                    self.ghost_parts.remove(&id);
                    self.ghosts.push_back((id, 0, 0, Vec::new()));
                } else {
                    let known = self.ghost_parts.entry(id).or_default();
                    if known.len() != parts as usize {
                        *known = vec![None; parts as usize];
                    }
                    known[part as usize] = Some(bytes);
                    if known.iter().all(Option::is_some) {
                        let whole = known.drain(..).flatten().flatten().collect();
                        self.ghost_parts.remove(&id);
                        self.ghosts.push_back((id, model, start_at, whole));
                    }
                }
            }
            Message::Tell { name, data } => {
                if self.scripts.len() < 1024 {
                    self.scripts.push_back((2, name, data));
                }
            }
            Message::Hidden { player_id } => {
                for remote in self.remotes.values_mut() {
                    if player_id == 0 || remote.id == player_id {
                        remote.sample = None;
                        remote.far = None;
                    }
                }
            }
            Message::Mount {
                model,
                position,
                heading,
                colours,
            } => self.player_events.push_back(PlayerEvent::Mount {
                model,
                position,
                heading,
                colours,
            }),
            Message::Hold { on, at } => self.player_events.push_back(PlayerEvent::Hold { on, at }),
            Message::Controls { off } => {
                self.player_events.push_back(PlayerEvent::Controls { off })
            }
            Message::Handling { model, fields } => {
                if self.handlings.len() < 1024 {
                    self.handlings.push_back((model, fields));
                }
            }
            Message::Camera {
                mode,
                position,
                look_at,
                target,
                fov,
                ms,
            } => self.player_events.push_back(PlayerEvent::Camera {
                mode,
                position,
                look_at,
                target,
                fov,
                ms,
            }),
            Message::CameraFade { out, ms, colour } => self
                .player_events
                .push_back(PlayerEvent::CameraFade { out, ms, colour }),
            Message::Collisions { player_id, off } => {
                if self.player_id == Some(player_id) {
                    self.own_collisions = off;
                } else if let Some(remote) = self.remotes.get_mut(&player_id) {
                    remote.collisions = off;
                }
            }
            Message::Actor {
                id,
                model,
                position,
                heading,
                flags,
            } => self.player_events.push_back(PlayerEvent::Actor {
                id,
                model,
                position,
                heading,
                flags,
            }),
            Message::Population { peds, vehicles } => self
                .player_events
                .push_back(PlayerEvent::Population { peds, vehicles }),
            Message::Mark {
                id,
                kind,
                position,
                toward,
                size,
            } => self.player_events.push_back(PlayerEvent::Mark {
                id,
                kind,
                position,
                toward,
                size,
            }),
            Message::Far { players } => {
                let now = Instant::now();
                for (player_id, x, y) in players {
                    if let Some(remote) = self.remotes.get_mut(&player_id) {
                        remote.far = Some(([x as f32, y as f32], now));
                    }
                }
            }
            Message::Chat { player_id, text } => {
                if self.chat.len() < 256 {
                    self.chat.push_back((player_id, text));
                }
            }
            // a client doesn't receive these
            Message::ScoresAsk
            | Message::Signal { .. }
            | Message::State(_)
            | Message::Vehicles(_)
            | Message::VehicleRegister { .. }
            | Message::Hurt { .. }
            | Message::Hit { .. } => {}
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
                    let identity = self.identity.as_ref().and_then(|identity| {
                        let context = handshake::identity_context(
                            &self.keys.public,
                            &cookie.server_public,
                            &cookie.cookie,
                        );
                        Some(handshake::Identity {
                            public: identity.public,
                            proof: crate::crypto::identity_proof(
                                identity,
                                &cookie.server_public,
                                &context,
                            )?,
                        })
                    });
                    let datagram = handshake::build_connect(
                        &self.keys.public,
                        cookie.time,
                        &cookie.cookie,
                        &cipher,
                        &self.name,
                        identity.as_ref(),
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
                    // the vehicles simulated here that moved, and now and then those that didn't; the ones
                    // sent longest ago first when there are more than a message holds
                    let mut due_vehicles: Vec<(Option<Instant>, u32, VehicleState)> = self
                        .owned
                        .iter()
                        .filter_map(|(&vehicle_id, owned)| {
                            let state = owned.state?;
                            let due = owned.sent.map_or(true, |(sent, when)| {
                                sent != state
                                    || now.duration_since(when) >= RESTING_VEHICLE_INTERVAL
                            });
                            due.then_some((owned.sent.map(|(_, when)| when), vehicle_id, state))
                        })
                        .collect();
                    due_vehicles.sort_by_key(|&(when, _, _)| when);
                    due_vehicles.truncate(MAX_VEHICLE_ENTRIES);
                    for &(_, vehicle_id, state) in &due_vehicles {
                        if let Some(owned) = self.owned.get_mut(&vehicle_id) {
                            owned.sent = Some((state, now));
                        }
                    }
                    let datagram = connection.build_datagram(now, clock, |_| {
                        let mut messages: Vec<Message> =
                            state.map(Message::State).into_iter().collect();
                        if !due_vehicles.is_empty() {
                            messages.push(Message::Vehicles(
                                due_vehicles
                                    .iter()
                                    .map(|&(_, vehicle_id, state)| (vehicle_id, state))
                                    .collect(),
                            ));
                        }
                        messages
                    });
                    self.last_data_send = Some(now);
                    self.send(&datagram);
                }
            }
            Stage::Ended => {}
        }
    }
}
