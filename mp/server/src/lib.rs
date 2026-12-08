//! The dedicated server: it accepts connections, checks what each client says about itself, and sends each client
//! the players nearest to it within a byte budget (mp/docs/architecture.md, decisions 1, 3 and 6; security.md).
//!
//! Phase 2's form: players and the vehicles they use, one space, no grid yet (every pair is looked at each tick).
//!
//! A vehicle is a thing of the world with an id of the server's. One game simulates it, its owner: the driver's
//! when it has one, otherwise the last driver's while that player stays near, then the nearest player's. The
//! server decides who the owner is and who has which seat (the first to ask), and believes a vehicle's place only
//! from its owner.

use std::collections::HashMap;
use std::io;
use std::net::{SocketAddr, UdpSocket};
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::{Duration, Instant};

use sao_core::conn::{peek_data_header, Connection, OpenError, MAX_UNACKED};
use sao_core::crypto::{
    derive_session_keys, identity_proof, identity_text, same_proof, Cipher, CookieSecret,
    Direction, KeyPair,
};
use sao_core::handshake::{self, Cookie, COOKIE_LIFETIME};
use sao_core::proto::{
    clean_name, packet, reject, state_flags, vehicle_flags, Message, PlayerState, SnapshotEntry,
    VehicleEntry, VehicleState, FULL_ARMOUR, FULL_HEALTH, MAX_DATAGRAM, MAX_SEATS,
    MAX_SNAPSHOT_ENTRIES, MAX_VEHICLE_ENTRIES, MESSAGE_HEADER_LENGTH, PROTOCOL_VERSION,
    SNAPSHOT_HEADER_LENGTH, TICK_RATE, TIMEOUT_MS, VEHICLE_MODELS,
};

pub mod gamemode;
mod worlds;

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
    /// the vehicle snapshot bytes a client is sent each tick
    pub vehicle_budget: usize,
    /// vehicles further than this from a client aren't sent to it
    pub vehicle_range: f32,
    /// the vehicles one player may have made the world's; the oldest empty one goes for a new one
    pub max_vehicles_per_player: usize,
    /// how far from a vehicle a player may be to register it or take a seat in it
    pub seat_distance: f32,
    /// how long a player is at the door of a driver's seat somebody has before it can pull that player out and
    /// have the seat: no less than opening the door and pulling takes in the game
    pub jack_time: Duration,
    /// how long before it came a sample can say it was sent, in milliseconds: older than that it's taken as that
    pub max_sample_age_ms: u32,
    /// an empty vehicle's owner keeps it within this distance; further, it goes to the nearest player
    pub owner_distance: f32,
    /// the most vehicles a client may register a second
    pub max_registers_per_second: u32,
    /// where players are put when they join and after they died, and the heading they face: each in turn. With
    /// none, a player stays where its game has it.
    pub spawn_points: Vec<([f32; 3], f32)>,
    /// the weapons a player is given each time it's put in the world: the game's number and the ammunition
    pub loadout: Vec<(u8, u16)>,
    /// how long a player stays dead
    pub respawn_delay: Duration,
    /// the world's clock when the server starts (hour, minute), and how long a minute of it lasts
    pub clock_start: (u8, u8),
    pub clock_minute: Duration,
    /// the world's weathers, as the game numbers them: each in turn for `weather_length`
    pub weathers: Vec<u8>,
    pub weather_length: Duration,
    /// the armour a player is put in the world with, 0 to `FULL_ARMOUR`
    pub armour: u8,
    /// whether a line of chat that starts with a slash is a command any player may give (a weapon, a place, the
    /// clock): for trying things by hand, until gamemodes decide who may do what
    pub commands: bool,
    /// whether a driver's own game may ask for its vehicle's doors to be locked. Off: who locks what, and with
    /// which key, is a gamemode's to decide (`lock_vehicle`), and no game has a key for it
    pub driver_locks: bool,
    /// the most hits a client may report a second, whatever it holds: more is no game's doing. What each weapon
    /// can do in a second is the weapon's (`weapon`).
    pub max_hits_per_second: u32,
    /// a player's lines of chat are passed on, this many within `chat_window`; the rest are dropped
    pub chat_lines: usize,
    pub chat_window: Duration,
    /// how much further than its gun's range a shooter may be from what it hit: the two have moved since
    pub hit_slack: f32,
    /// what a bullet in the head takes, as a multiple of the weapon's damage
    pub head_damage: f32,
    /// how long after a player was last hurt by another's fire or gas, or its vehicle hit, its death is that
    /// player's doing
    pub credit_time: Duration,
    /// the guns a player can fire from a vehicle's seat
    pub seat_weapons: Vec<u8>,
    /// the same for fists and blades, whose reach is an arm's
    pub melee_slack: f32,
    /// the most things a client may throw or launch a second
    pub max_projectiles_per_second: u32,
    /// how far from its player a thing thrown or launched may start
    pub projectile_distance: f32,
    /// how long after a player threw or launched something its blast can hurt
    pub blast_time: Duration,
    /// how near its spawn point a player's game has to say it is for the server to take it as there
    pub spawn_distance: f32,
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
            vehicle_budget: 600,
            vehicle_range: 300.0,
            max_vehicles_per_player: 8,
            seat_distance: 20.0,
            jack_time: Duration::from_millis(1000),
            max_sample_age_ms: 500,
            owner_distance: 200.0,
            max_registers_per_second: 4,
            spawn_points: Vec::new(),
            loadout: Vec::new(),
            respawn_delay: Duration::from_secs(5),
            clock_start: (12, 0),
            clock_minute: Duration::from_secs(1),
            weathers: vec![1],
            weather_length: Duration::from_secs(600),
            armour: 0,
            commands: false,
            driver_locks: false,
            max_hits_per_second: 150,
            chat_lines: 5,
            chat_window: Duration::from_secs(5),
            hit_slack: 20.0,
            head_damage: 2.0,
            credit_time: Duration::from_secs(10),
            // pistols and submachine guns: held in one hand
            seat_weapons: vec![22, 23, 24, 28, 29, 32],
            melee_slack: 4.0,
            // each can be told twice: thrown, and gone off
            max_projectiles_per_second: 8,
            projectile_distance: 15.0,
            blast_time: Duration::from_secs(15),
            spawn_distance: 8.0,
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
    /// a vehicle no game sends: a model that isn't a vehicle's, an orientation that isn't one, a place too far
    /// from the player that registers it
    BadVehicle,
    /// a weapon in its hands that the server didn't give it
    BadWeapon,
    /// a hit no game reports: with a weapon it doesn't hold or that hurts nobody, on itself
    BadHit,
    /// a thing no game throws: of a weapon it wasn't given or that isn't thrown, nowhere
    BadProjectile,
}

/// How a weapon hurts.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Kind {
    /// a bullet, which hits at once
    Bullet,
    /// fists, or what's held in them
    Melee,
    /// what it throws or launches blows up: it hurts for a while after it was thrown
    Blast,
}

/// What the server knows of a weapon that hurts players. Until gamemodes set them, the numbers are near the
/// game's own (weapon.dat, melee.dat). Fire, gas and paint aren't here: what they do to a player is its own
/// game's to say, as a fall is.
#[derive(Clone, Copy, Debug)]
struct Weapon {
    kind: Kind,
    /// what a hit takes from a player's armour, then health
    damage: u8,
    /// how far it carries: the shooter is no further than this from what it hit
    range: f32,
    /// the most hits it makes in a second: a shotgun's shell is many
    rate: f32,
    /// the hits one round of its ammunition can make; 0 for what takes none (fists, blades), and for what is
    /// thrown, whose ammunition is counted when it's thrown
    hits_a_round: u32,
}

/// The weapon numbered `weapon` by the game, if it hurts players.
fn weapon(weapon: u8) -> Option<Weapon> {
    let bullet = |damage, range, rate, hits_a_round| Weapon {
        kind: Kind::Bullet,
        damage,
        range,
        rate,
        hits_a_round,
    };
    let melee = |damage, rate| Weapon {
        kind: Kind::Melee,
        damage,
        range: 3.0,
        rate,
        hits_a_round: 0,
    };
    let blast = |damage, range| Weapon {
        kind: Kind::Blast,
        damage,
        range,
        rate: 8.0,
        hits_a_round: 0,
    };
    Some(match weapon {
        0 => melee(5, 4.0),                // fists
        1 => melee(10, 4.0),               // brass knuckles
        2 => melee(12, 4.0),               // golf club
        3 => melee(10, 4.0),               // nightstick
        4 => melee(15, 4.0),               // knife
        5 => melee(12, 4.0),               // baseball bat
        6 => melee(12, 4.0),               // shovel
        7 => melee(10, 4.0),               // pool cue
        8 => melee(35, 4.0),               // katana
        9 => melee(15, 15.0),              // chainsaw: it cuts as long as it touches
        10..=13 => melee(6, 4.0),          // the toys
        14 => melee(5, 4.0),               // flowers
        15 => melee(8, 4.0),               // cane
        16 => blast(250, 80.0), // grenade: what the game takes at its foot, and less further (blast_strength)
        18 => blast(25, 80.0),  // molotov: its blast; the fire is each player's game's to say
        22 => bullet(25, 35.0, 6.0, 1), // pistol
        23 => bullet(40, 35.0, 5.0, 1), // silenced pistol
        24 => bullet(70, 35.0, 4.0, 1), // desert eagle
        25 => bullet(10, 40.0, 30.0, 15), // shotgun, a pellet
        26 => bullet(10, 35.0, 45.0, 15), // sawn-off
        27 => bullet(15, 40.0, 60.0, 15), // combat shotgun
        28 => bullet(20, 35.0, 40.0, 1), // micro uzi, one in each hand
        29 => bullet(25, 45.0, 20.0, 1), // mp5
        30 => bullet(30, 70.0, 15.0, 1), // ak-47
        31 => bullet(30, 90.0, 15.0, 1), // m4
        32 => bullet(20, 35.0, 40.0, 1), // tec-9
        33 => bullet(75, 100.0, 3.0, 1), // rifle
        34 => bullet(125, 300.0, 3.0, 1), // sniper rifle
        35 | 36 => blast(250, 300.0), // rockets
        38 => bullet(140, 75.0, 100.0, 1), // minigun
        39 => blast(250, 300.0), // satchel charge
        46 => melee(0, 4.0),    // parachute: worn, and hurts nobody
        _ => return None,
    })
}

/// The detonator: the game hands it to a player that threw a satchel charge.
const DETONATOR: u8 = 40;
const SATCHEL: u8 = 39;

/// Whether the weapon is thrown or launched: its game says so (`Message::Projectile`) and the others show it.
fn is_thrown(weapon: u8) -> bool {
    matches!(weapon, 16 | 17 | 18 | 35 | 36 | SATCHEL)
}

/// The fastest a thing thrown or launched moves, with room: a rocket.
const MAX_PROJECTILE_SPEED: f32 = 400.0;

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
    pub bad_vehicle: u64,
    pub bad_weapon: u64,
    pub bad_hit: u64,
    pub bad_projectile: u64,
    /// things thrown or launched, passed on to the others
    pub projectiles: u64,
    /// those from too far from their player, too fast, or with no ammunition left
    pub projectiles_refused: u64,
    /// hits that took health
    pub hits: u64,
    /// hits from too far, on a player already dead, faster than the weapon makes them or past its ammunition:
    /// honest games report those too, as what they show is late
    pub hits_refused: u64,
    /// bullets and blasts on vehicles, passed on to the games that simulate them
    pub vehicle_hits: u64,
    /// crashes between two players' vehicles that one game decided for the other, passed on to it
    pub crashes: u64,
    /// those that weren't believed (not its vehicle, too far apart, harder than the two were moving) or came too
    /// many at once: an honest game's can be late, too
    pub crashes_refused: u64,
    /// lines of chat passed on, and dropped (empty, or too many at once)
    pub chat_lines: u64,
    pub chat_refused: u64,
    pub deaths: u64,
    pub spawns: u64,
    pub vehicles_registered: u64,
    /// seats asked for that were somebody else's, or too far: a race between honest players counts here too
    pub seats_refused: u64,
    /// drivers pulled out of their seat by a player that took it
    pub seats_taken: u64,
    /// vehicle samples from a game that doesn't simulate the vehicle (any more)
    pub not_the_owner: u64,
    /// samples left out because a datagram sent after theirs came first
    pub overtaken: u64,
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
            + self.bad_vehicle
            + self.bad_weapon
            + self.bad_hit
            + self.bad_projectile
    }

    fn count(&mut self, violation: Violation) {
        match violation {
            Violation::NotFinite => self.not_finite += 1,
            Violation::BadCommands => self.bad_commands += 1,
            Violation::OutOfWorld => self.out_of_world += 1,
            Violation::TooFast => self.too_fast += 1,
            Violation::TooManyMessages => self.too_many_messages += 1,
            Violation::NotAClientMessage => self.not_a_client_message += 1,
            Violation::BadWeapon => self.bad_weapon += 1,
            Violation::BadHit => self.bad_hit += 1,
            Violation::BadProjectile => self.bad_projectile += 1,
            Violation::BadVehicle => self.bad_vehicle += 1,
        }
    }
}

struct Player {
    id: u16,
    name: String,
    /// who it is, from one connection to the next (crypto::identity_text); empty for a client that has none
    identity: String,
    /// what it looks like: a ped's model
    skin: u16,
    last_skin: Option<Instant>,
    kills: u16,
    deaths: u16,
    last_scores: Option<Instant>,
    /// what it is at because the server said so: the action, and the animation that lasts (its flags, its file's
    /// name and its own)
    pose: (u8, u8, String, String),
    /// what the gamemode took from it (`proto::controls`' bits), what it goes through (`proto::collisions`' bits)
    /// and the actors it is shown, by their numbers
    controls_off: u8,
    collisions_off: u8,
    actors: Vec<u8>,
    /// the gamemode gave the vehicle it drives a handling of its own, or put its camera somewhere
    own_handling: bool,
    own_camera: bool,
    /// a knife from behind is being played on it: when it dies of it, and whose knife
    stealth: Option<(Instant, u16)>,
    /// where in the list of players its next `Far` starts
    far_from: usize,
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
    /// for each vehicle's id, the tick it was last sent to this one
    vehicle_last_sent: HashMap<u32, u64>,
    /// the seat it holds or is getting into
    seat: Option<(u32, u8)>,
    last_refusal: Option<Instant>,
    /// the vehicle whose driver it is pulling out to have its seat, and since when it's been at its door
    jacking: Option<(u32, Instant)>,
    registers_this_second: u32,
    /// its health and armour, which only the server raises
    health: u8,
    armour: u8,
    /// its game has said it has the armour it was last put in the world with
    armour_shown: bool,
    alive: bool,
    /// when it's put back in the world, once dead
    respawn_at: Option<Instant>,
    /// it has been put in the world once
    spawned: bool,
    /// where it was last put: its samples count from when its game says it's there
    awaiting: Option<[f32; 3]>,
    /// the weapons it was given
    weapons: Vec<u8>,
    /// what's left of each one's ammunition, counted in the hits it can make (`Weapon::hits_a_round`) or, for
    /// what is thrown, in throws
    ammunition: Vec<(u8, u32)>,
    hits_this_second: u32,
    chat_times: Vec<Instant>,
    /// the drive being recorded for the gamemode (worlds.rs's `record`): the frames of the vehicle it was given,
    /// as its game says them, stamped on the server's clock
    recording: Option<Vec<u8>>,
    /// when its display scripts last said something to the gamemode: a few a second, the rest is dropped
    signal_times: Vec<Instant>,
    projectiles_this_second: u32,
    crashes_this_second: u32,
    /// the seconds of fire it has in hand: a hit takes what its weapon needs to make one, and time gives it back
    fire: f32,
    fire_at: Instant,
    /// what it threw or launched can hurt until then
    blast_until: Option<Instant>,
    /// the satchel charges it has laid and not set off
    charges: u32,
    /// where what it threw lately went off, and when: its game says, and what a blast takes depends on how far
    blasts: Vec<([f32; 3], Instant)>,
    /// the player whose fire or gas last hurt it in its own game, the weapon, and when
    hurt_by: Option<(u16, u8, Instant)>,
    /// the world it is in: it sees, and is seen by, those of the same one only (worlds.rs)
    world: u32,
    /// held where it is, and until when (never: until let go)
    held: Option<([f32; 3], Option<Instant>)>,
    /// the places the gamemode waits for it at: a number of the gamemode's, where, and how near
    watches: Vec<(u8, [f32; 3], f32)>,
    /// the server gave it a vehicle, which its game hasn't registered yet
    mounting: bool,
}

impl Player {
    /// Takes one hit's worth (or one throw) from what's left of the weapon's ammunition; false if there's none.
    fn take_ammunition(&mut self, weapon: u8) -> bool {
        match self.ammunition.iter_mut().find(|(held, _)| *held == weapon) {
            Some((_, left)) if *left > 0 => {
                *left -= 1;
                true
            }
            _ => false,
        }
    }

    /// Whether the weapon made this hit no sooner than it can after its last ones.
    fn take_fire(&mut self, rate: f32, now: Instant) -> bool {
        // two seconds' worth in hand: its hits come in bunches when the way here is bad
        const MOST: f32 = 2.0;
        self.fire = (self.fire + now.duration_since(self.fire_at).as_secs_f32()).min(MOST);
        self.fire_at = now;
        let cost = 1.0 / rate;
        if self.fire < cost {
            return false;
        }
        self.fire -= cost;
        true
    }
}

struct Vehicle {
    id: u32,
    model: u16,
    /// the player whose game simulates it; 0 for nobody's
    owner: u16,
    /// the player that made it the world's, for the limit on how many one may
    registered_by: u16,
    /// the token it was registered with: the same player asking again with it is told the same vehicle
    token: u32,
    /// the last sample accepted, when it was sent on the server's clock, and when it came
    state: VehicleState,
    time_ms: u32,
    /// the player that sample came from
    stamped_by: u16,
    when: Instant,
    /// the tick its state last changed
    changed: u64,
    /// the player whose bullet or blast last hit it, and when: if it blows up, who did it
    last_hit: Option<(u16, Instant)>,
    /// the fastest it has moved lately, and when: what a crash can do to another vehicle (`vehicle_crash`)
    peak: (f32, Instant),
    /// the player in each seat, 0 for none
    seats: [u16; MAX_SEATS as usize],
    /// the player that locked its doors, 0 while they aren't: nobody else is given a seat in it
    locked_by: u16,
    /// the world it is in
    world: u32,
    /// the player the server gave it to (worlds.rs's `mount`), 0 for none: it goes when that player is given
    /// another, or leaves
    given: u16,
}

impl Vehicle {
    fn is_empty(&self) -> bool {
        self.seats.iter().all(|&player| player == 0)
    }
}

pub struct Server {
    socket: UdpSocket,
    keys: KeyPair,
    cookie_secret: CookieSecret,
    epoch: Instant,
    config: Config,
    players: HashMap<u32, Player>,
    by_key: HashMap<[u8; 32], u32>,
    vehicles: HashMap<u32, Vehicle>,
    next_vehicle_id: u32,
    /// reliable messages for players by id, queued where the players can't be reached and sent after
    outbox: Vec<(u16, Message)>,
    tick: u64,
    next_tick: Instant,
    /// the world's weather as last told, and when the world is next told to everybody
    weather_told: u8,
    next_world: Instant,
    /// when the players are next told where the far ones are
    next_far: Instant,
    /// the gamemode's program, when the server runs one (gamemode.rs)
    gamemode: Option<gamemode::Host>,
    /// the gamemode's display scripts, by name: what every player's game is sent, those who join later too
    scripts: Vec<(String, Vec<u8>)>,
    /// whether the players' games make their own people, and their own traffic: what one that joins is told
    population: (bool, bool),
    /// how the vehicles of a model handle, as the gamemode said for everybody: what differs from the game's own
    handling: HashMap<u16, Vec<(u8, u32)>>,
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
    if !state.commands_are_valid() {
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

/// What a vehicle's sample has to pass: numbers that are numbers, an orientation that is one, a place in the
/// world, and no further from the last one than the fastest vehicle goes.
fn check_vehicle(
    config: &Config,
    previous: Option<&Vehicle>,
    state: &VehicleState,
    now: Instant,
) -> Result<(), Violation> {
    if !state.is_valid() {
        return Err(Violation::BadVehicle);
    }
    // a wreck stays one
    let wrecked = |state: &VehicleState| state.flags & vehicle_flags::WRECKED != 0;
    if previous.is_some_and(|vehicle| wrecked(&vehicle.state)) && !wrecked(state) {
        return Err(Violation::BadVehicle);
    }
    let [x, y, z] = state.position;
    if x.abs() > WORLD_LIMIT_XY
        || y.abs() > WORLD_LIMIT_XY
        || !(WORLD_MIN_Z..=WORLD_MAX_Z).contains(&z)
    {
        return Err(Violation::OutOfWorld);
    }
    if let Some(vehicle) = previous {
        let seconds = now.duration_since(vehicle.when).as_secs_f32();
        let allowed = config.max_speed * seconds + config.speed_slack;
        if distance(&vehicle.state.position, &state.position) > allowed {
            return Err(Violation::TooFast);
        }
    }
    Ok(())
}

/// `time` is before `reference`, on clocks that wrap
fn is_before(time: u32, reference: u32) -> bool {
    time != reference && reference.wrapping_sub(time) < u32::MAX / 2
}

/// `outbox`'s player for a message to everybody
const EVERYBODY: u16 = 0;
/// Datagrams more than the one of a tick, for a player with reliable messages not sent once yet: at 30 ticks a
/// second and 1000 bytes each, 240 kB/s more.
const BACKLOG_DATAGRAMS: usize = 8;
/// the most a player's display scripts say to the gamemode in a second
const MAX_SIGNALS_A_SECOND: usize = 20;

/// Gives the player the seat its sample says it has or is getting into, if it's free and near, and frees the one
/// it had. Says whether the sample stands: `Err` when the seat isn't the player's to have. A driver that has sat
/// down becomes the vehicle's owner at once; one still getting in does at the next tick's settling, as the door it
/// opens is its game's to move.
///
/// A driver's seat somebody has can be taken from it, as the game has a player pull a driver out: the player is
/// at its door first (its sample stands, the seat stays the driver's), and once it has been there `jack_time`
/// and says it sat, the seat is its own. `Ok(Some(id))` then names the player that lost it.
fn take_seat(
    config: &Config,
    vehicles: &mut HashMap<u32, Vehicle>,
    player: &mut Player,
    state: &PlayerState,
    outbox: &mut Vec<(u16, Message)>,
    now: Instant,
) -> Result<Option<u16>, ()> {
    let wanted = state
        .has_vehicle()
        .then_some((state.vehicle_id, state.seat));
    if wanted.map(|(vehicle_id, _)| vehicle_id) != player.jacking.map(|(vehicle_id, _)| vehicle_id)
    {
        player.jacking = None; // it gave up, or goes for another
    }
    let mut thrown_out = None;
    if wanted != player.seat {
        let mut at_the_door = false;
        if let Some((vehicle_id, seat)) = wanted {
            let Some(vehicle) = vehicles.get(&vehicle_id) else {
                return Err(());
            };
            // from where the player was, or is: a player on foot sends its own place, one sat the vehicle's
            let from = player
                .sample
                .map_or(state.position, |(own, _, _)| own.position);
            if distance(&from, &vehicle.state.position) > config.seat_distance {
                return Err(());
            }
            // locked: nobody gets in, by a door or by force, but the player that locked it
            if vehicle.locked_by != 0 && vehicle.locked_by != player.id {
                return Err(());
            }
            let holder = vehicle.seats[seat as usize];
            if holder != 0 {
                let entering = state.flags & state_flags::ENTERING != 0;
                match player.jacking {
                    Some(_) if entering => at_the_door = true,
                    Some((_, since)) if now.duration_since(since) >= config.jack_time => {
                        thrown_out = Some(holder)
                    }
                    None if entering => {
                        player.jacking = Some((vehicle_id, now));
                        at_the_door = true;
                    }
                    _ => return Err(()),
                }
            }
        }
        if let Some((vehicle_id, seat)) = player.seat.take() {
            if let Some(vehicle) = vehicles.get_mut(&vehicle_id) {
                vehicle.seats[seat as usize] = 0;
            }
        }
        if at_the_door {
            return Ok(None);
        }
        if let Some((vehicle_id, seat)) = wanted {
            if let Some(vehicle) = vehicles.get_mut(&vehicle_id) {
                vehicle.seats[seat as usize] = player.id;
            }
            player.seat = wanted;
            player.jacking = None;
        }
    }
    // sat at the wheel: its game simulates the vehicle from now on
    if let Some((vehicle_id, 0)) = wanted {
        if state.flags & state_flags::VEHICLE != 0 {
            if let Some(vehicle) = vehicles.get_mut(&vehicle_id) {
                if vehicle.owner != player.id {
                    let message = Message::VehicleOwner {
                        vehicle_id,
                        owner: player.id,
                    };
                    if vehicle.owner != 0 {
                        outbox.push((vehicle.owner, message.clone()));
                    }
                    player.connection.queue_reliable(&message);
                    vehicle.owner = player.id;
                }
            }
        }
    }
    Ok(thrown_out)
}

/// Locks a vehicle's doors for everybody but `keeper` (`Some(0)`: for everybody), or unlocks them (`None`), and
/// tells the players: nobody it is locked for is given a seat in it (`take_seat`), and their games make it the
/// game's own lock. What a gamemode calls; a driver's own game only where `Config::driver_locks` is set. False
/// for a vehicle that isn't the world's.
fn lock_vehicle(
    vehicles: &mut HashMap<u32, Vehicle>,
    outbox: &mut Vec<(u16, Message)>,
    vehicle_id: u32,
    keeper: Option<u16>,
) -> bool {
    let Some(vehicle) = vehicles.get_mut(&vehicle_id) else {
        return false;
    };
    vehicle.locked_by = match keeper {
        Some(0) => LOCKED_FOR_ALL,
        Some(keeper) => keeper,
        None => 0,
    };
    let locked = keeper.is_some();
    outbox.push((EVERYBODY, Message::VehicleLock { vehicle_id, locked }));
    if let Some(keeper) = keeper.filter(|&keeper| keeper != 0) {
        outbox.push((
            keeper,
            Message::VehicleLock {
                vehicle_id,
                locked: false,
            },
        ));
    }
    true
}

/// `Vehicle::locked_by` of a vehicle locked for every player (no player has this id: `EVERYBODY` is 0)
const LOCKED_FOR_ALL: u16 = u16::MAX;

/// A place near `position` with no vehicle on it: a player put into a car, or a wreck that burns, is crushed or
/// burnt by its own game at once (the car a player died in is where it comes back, with one spawn point). The
/// place itself when it is free, or when nothing near is.
fn clear_of_vehicles(vehicles: &HashMap<u32, Vehicle>, position: [f32; 3]) -> [f32; 3] {
    const TOO_NEAR: f32 = 4.5;
    let free = |at: [f32; 3]| {
        vehicles.values().all(|vehicle| {
            let [x, y, z] = vehicle.state.position;
            (z - at[2]).abs() > 4.0 || (x - at[0]).hypot(y - at[1]) > TOO_NEAR
        })
    };
    if free(position) {
        return position;
    }
    for ring in 1..=3 {
        for step in 0..8 {
            let angle = step as f32 * std::f32::consts::FRAC_PI_4;
            let away = TOO_NEAR + 1.5 * ring as f32;
            let at = [
                position[0] + away * angle.cos(),
                position[1] + away * angle.sin(),
                position[2],
            ];
            if free(at) {
                return at;
            }
        }
    }
    position
}

/// Puts the player in the world: whole, with the server's weapons, at the next spawn point, or where it is (`at`)
/// when the server has none. Its game is told, and its samples count again once it says it's there.
fn spawn(
    config: &Config,
    vehicles: &HashMap<u32, Vehicle>,
    player: &mut Player,
    at: Option<([f32; 3], f32)>,
    turn: u64,
) {
    spawn_at(config, vehicles, player, at, turn, false)
}

/// As `spawn`; `there` puts the player at `at` whatever the server's spawn points (the gamemode's own place).
fn spawn_at(
    config: &Config,
    vehicles: &HashMap<u32, Vehicle>,
    player: &mut Player,
    at: Option<([f32; 3], f32)>,
    turn: u64,
    there: bool,
) {
    let (position, heading) = if config.spawn_points.is_empty() || (there && at.is_some()) {
        at.unwrap_or(([0.0; 3], 0.0))
    } else {
        let (position, heading) = config.spawn_points[turn as usize % config.spawn_points.len()];
        (clear_of_vehicles(vehicles, position), heading)
    };
    // with no place of the server's, a player joining stays where it is: nothing to wait for
    let placed = !config.spawn_points.is_empty() || player.spawned || there;
    player.spawned = true;
    player.alive = true;
    player.health = FULL_HEALTH;
    player.armour = config.armour.min(FULL_ARMOUR);
    player.armour_shown = false;
    player.blast_until = None;
    player.charges = 0;
    player.respawn_at = None;
    player.awaiting = placed.then_some(position);
    player.sample = None;
    player.weapons = config.loadout.iter().map(|&(weapon, _)| weapon).collect();
    player.ammunition = config
        .loadout
        .iter()
        .map(|&(held, rounds)| {
            let hits = weapon(held).map_or(1, |weapon| weapon.hits_a_round.max(1));
            (held, rounds as u32 * hits)
        })
        .collect();
    player.connection.queue_reliable(&Message::Spawn {
        placed,
        position,
        heading,
        health: FULL_HEALTH,
        armour: player.armour,
        weapons: config.loadout.clone(),
    });
}

/// How long the place where something went off is good for: its blast's hits come right after.
const BLAST_FRESH: Duration = Duration::from_secs(3);
/// The knife, as the game numbers weapons; how far apart a knife from behind can be, and how long it is played
/// before its victim dies of it.
const KNIFE: u8 = 4;
const STEALTH_REACH: f32 = 3.5;
const STEALTH_TIME: Duration = Duration::from_millis(1800);
/// How far from a vehicle's middle a hit on it can be.
const VEHICLE_REACH: f32 = 12.0;
/// A crash one game decides for another's vehicle (`Server::vehicle_crash`): how far apart the two can be as the
/// server has them, how long a vehicle's fastest speed is remembered, what a crash can change of a vehicle's speed
/// over the two's speeds (a light car thrown by a heavy one leaves at up to twice the speed they met at) and at
/// most, and of its turn; how far from where the server has it the crash can be said to have left it; and how many
/// a game can report a second.
const CRASH_REACH: f32 = 25.0;
const CRASH_LEFT_REACH: f32 = 12.0;
const CRASH_MEMORY: Duration = Duration::from_millis(1500);
const CRASH_SLACK: f32 = 5.0;
const MAX_CRASH_PUSH: f32 = 90.0;
const MAX_CRASH_SPIN: f32 = 20.0;
const MAX_CRASHES_PER_SECOND: u32 = 30;
/// how far behind a vehicle the one it tows can be, centre to centre: the longest trailer's, with room
const TOW_REACH: f32 = 20.0;
/// What a blast up close takes from a vehicle, as the game's does (a new one has 1000).
const VEHICLE_BLAST_DAMAGE: f32 = 1100.0;
/// The weapon a death in a vehicle that blew up is told as, the game's number for it.
const VEHICLE_EXPLOSION: u8 = 51;

/// How far a thrown or launched weapon's blast reaches, as the game has it.
fn blast_radius(weapon: u8) -> f32 {
    match weapon {
        18 => 6.0,
        35 | 36 => 10.0,
        _ => 9.0,
    }
}

/// The weapons whose harm lingers and is each player's own game's to take: tear gas, a molotov's fire, the
/// flamethrower, the spray can, the extinguisher.
fn is_lingering(weapon: u8) -> bool {
    matches!(weapon, 17 | 18 | 37 | 41 | 42)
}

/// How much of a blast reaches `at`, 0 to 1, from the nearest of the places where the thrower's things went off
/// lately: all of it within half the radius, then less, to nothing at the radius (CWorld::
/// TriggerExplosionSectorList). `size` is how far `at`'s edge is from its middle.
fn blast_strength(
    blasts: &[([f32; 3], Instant)],
    radius: f32,
    at: &[f32; 3],
    size: f32,
    now: Instant,
) -> f32 {
    blasts
        .iter()
        .filter(|(_, when)| now.duration_since(*when) < BLAST_FRESH)
        .map(|(place, _)| {
            let away = (distance(place, at) - size).max(0.0);
            (2.0 * (radius - away) / radius).clamp(0.0, 1.0)
        })
        .fold(0.0, f32::max)
}

fn length(v: &[f32; 3]) -> f32 {
    (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]).sqrt()
}

fn distance(a: &[f32; 3], b: &[f32; 3]) -> f32 {
    let (dx, dy, dz) = (a[0] - b[0], a[1] - b[1], a[2] - b[2]);
    (dx * dx + dy * dy + dz * dz).sqrt()
}

impl Server {
    /// The world's clock and weather now.
    fn world(&self) -> Message {
        let elapsed = self.epoch.elapsed();
        let minute = self.config.clock_minute.max(Duration::from_millis(1));
        let (hour, start) = self.config.clock_start;
        let minutes =
            (hour as u128 * 60 + start as u128 + elapsed.as_millis() / minute.as_millis()) % 1440;
        let weather = if self.config.weathers.is_empty() {
            1
        } else {
            let length = self.config.weather_length.max(Duration::from_secs(1));
            let turn = (elapsed.as_secs() / length.as_secs()) as usize;
            self.config.weathers[turn % self.config.weathers.len()]
        };
        Message::World {
            hour: (minutes / 60) as u8,
            minute: (minutes % 60) as u8,
            weather: weather.min(sao_core::proto::MAX_WEATHER),
        }
    }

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
            vehicles: HashMap::new(),
            next_vehicle_id: 1,
            outbox: Vec::new(),
            tick: 0,
            next_tick: now,
            weather_told: u8::MAX,
            next_world: now,
            next_far: now,
            gamemode: None,
            scripts: Vec::new(),
            population: (true, true),
            handling: HashMap::new(),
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

    pub fn vehicle_count(&self) -> usize {
        self.vehicles.len()
    }

    /// Queues what `outbox` holds on its players' connections. `None` as the player means everybody.
    fn flush_outbox(&mut self) {
        if self.outbox.is_empty() {
            return;
        }
        let outbox = std::mem::take(&mut self.outbox);
        for (player_id, message) in outbox {
            for player in self.players.values_mut() {
                if player_id == EVERYBODY || player.id == player_id {
                    player.connection.queue_reliable(&message);
                }
            }
        }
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
        // the world's clock and weather: to everybody when the weather changes, and every half minute so that no
        // game's clock drifts
        if let Message::World { weather, .. } = self.world() {
            if weather != self.weather_told || started >= self.next_world {
                self.weather_told = weather;
                self.next_world = started + Duration::from_secs(30);
                let world = self.world();
                self.outbox.push((EVERYBODY, world));
            }
        }
        if started >= self.next_far {
            self.next_far = started + Duration::from_secs(2);
            self.tell_far();
        }
        let dying: Vec<(u16, u16)> = self
            .players
            .values_mut()
            .filter(|player| player.stealth.is_some_and(|(when, _)| started >= when))
            .filter_map(|player| player.stealth.take().map(|(_, killer)| (player.id, killer)))
            .collect();
        for (victim, killer) in dying {
            self.kill(victim, killer, KNIFE, started);
        }
        self.gamemode_step(started);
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
        let Some((name, claimed)) = connect.open(&cipher) else {
            self.stats.handshakes_ignored += 1;
            return;
        };
        // who it says it is, if it is: the proof is the one this server makes for this connection from the
        // identity's public key. A claim that doesn't hold isn't a player without an identity, it's nobody.
        let identity = match claimed {
            None => String::new(),
            Some(claimed) => {
                let context = handshake::identity_context(
                    &connect.client_public,
                    &self.keys.public,
                    &connect.cookie,
                );
                let holds = identity_proof(&self.keys, &claimed.public, &context)
                    .is_some_and(|proof| same_proof(&proof, &claimed.proof));
                if !holds {
                    self.stats.handshakes_ignored += 1;
                    return;
                }
                identity_text(&claimed.public)
            }
        };

        // the accept was lost and the client asks again: the same answer, no second player
        if let Some(&connection_id) = self.by_key.get(&connect.client_public) {
            self.send(from, &handshake::build_accept(connection_id, &cipher));
            return;
        }
        // one identity is one player: the same one coming in again (its game crashed, or it runs on a second
        // computer) takes the place of the one that was here
        if !identity.is_empty() {
            let before = self
                .players
                .iter()
                .find(|(_, player)| player.identity == identity);
            if let Some(before) = before.map(|(connection, _)| *connection) {
                self.remove_player(before, "its identity connected again");
            }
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
        connection.queue_reliable(&self.world());
        for other in self.players.values_mut() {
            connection.queue_reliable(&Message::Joined {
                player_id: other.id,
                name: other.name.clone(),
                skin: other.skin,
            });
            other.connection.queue_reliable(&Message::Joined {
                player_id: id,
                name: name.clone(),
                skin: 0,
            });
            if other.collisions_off != 0 {
                connection.queue_reliable(&Message::Collisions {
                    player_id: other.id,
                    off: other.collisions_off,
                });
            }
            if other.pose != (0, 0, String::new(), String::new()) {
                connection.queue_reliable(&Message::Pose {
                    player_id: other.id,
                    action: other.pose.0,
                    flags: other.pose.1,
                    library: other.pose.2.clone(),
                    name: other.pose.3.clone(),
                });
            }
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
                identity,
                skin: 0,
                last_skin: None,
                controls_off: 0,
                collisions_off: 0,
                actors: Vec::new(),
                own_handling: false,
                own_camera: false,
                kills: 0,
                deaths: 0,
                last_scores: None,
                pose: (0, 0, String::new(), String::new()),
                stealth: None,
                far_from: 0,
                address: from,
                public_key: connect.client_public,
                connection,
                sample: None,
                violations: 0,
                states_this_second: 0,
                second_started: now,
                last_sent: Vec::new(),
                vehicle_last_sent: HashMap::new(),
                seat: None,
                last_refusal: None,
                jacking: None,
                registers_this_second: 0,
                health: FULL_HEALTH,
                armour: 0,
                armour_shown: false,
                alive: true,
                respawn_at: None,
                spawned: false,
                awaiting: None,
                weapons: Vec::new(),
                ammunition: Vec::new(),
                hits_this_second: 0,
                chat_times: Vec::new(),
                signal_times: Vec::new(),
                recording: None,
                world: 0,
                held: None,
                watches: Vec::new(),
                mounting: false,
                projectiles_this_second: 0,
                crashes_this_second: 0,
                fire: 2.0,
                fire_at: now,
                blast_until: None,
                charges: 0,
                blasts: Vec::new(),
                hurt_by: None,
            },
        );
        self.by_key.insert(connect.client_public, connection_id);
        if let Some(player) = self.players.get(&connection_id) {
            let id = player.id;
            self.send_scripts(id);
            let Some(player) = self.players.get(&connection_id) else {
                return;
            };
            self.gamemode_joined(player.id, &player.name, &player.identity);
            self.gamemode_spawned(player.id);
        }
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
            player.registers_this_second = 0;
            player.hits_this_second = 0;
            player.projectiles_this_second = 0;
            player.crashes_this_second = 0;
        }
        let mut hits: Vec<(u16, u16, u8, u8)> = Vec::new();
        let mut vehicle_hits: Vec<(u16, u32, u8, u8, [f32; 3])> = Vec::new();
        #[allow(clippy::type_complexity)]
        let mut crashes: Vec<(
            u16,
            u32,
            u32,
            u32,
            u8,
            [f32; 3],
            [f32; 4],
            [f32; 3],
            [f32; 3],
        )> = Vec::new();
        let mut hurts: Vec<(u16, u16, u8)> = Vec::new();
        let mut said: Vec<String> = Vec::new();
        let mut signals: Vec<(String, Vec<u8>)> = Vec::new();
        let mut new_skin: Option<u16> = None;
        let mut asked_scores = false;
        let mut ended_pose = false;
        let mut knifed: Option<u16> = None;
        let mut thrown: Vec<Message> = Vec::new();
        let mut died = false;
        // the player it pulled out of a driver's seat, and the vehicle
        let mut thrown_out: Option<(u16, u32)> = None;
        // the places the gamemode waits for this player at, reached: the watch's number and when
        let mut reached: Vec<(u8, f64)> = Vec::new();
        // when the client sent this, on the server's clock: its samples are of then, not of when they arrive, so
        // that the way here being longer for one datagram than the next doesn't bend the path the others are shown
        let sent = player
            .connection
            .sent_at(clock, self.config.max_sample_age_ms);
        let tick = self.tick;
        for message in messages {
            let violation = match message {
                Message::State(state) => {
                    player.states_this_second += 1;
                    if player.states_this_second > self.config.max_states_per_second {
                        Some(Violation::TooManyMessages)
                    } else {
                        let stale = player
                            .sample
                            .map_or(false, |(_, before, _)| is_before(sent, before));
                        // put in the world when its game first says where it is; its samples count once its
                        // game says it's where it was put, and alive
                        if !player.spawned {
                            spawn(
                                &self.config,
                                &self.vehicles,
                                player,
                                Some((state.position, state.heading)),
                                self.stats.spawns,
                            );
                            self.stats.spawns += 1;
                            // the vehicles that were locked before it came
                            for vehicle in self
                                .vehicles
                                .values()
                                .filter(|vehicle| vehicle.locked_by != 0)
                            {
                                player.connection.queue_reliable(&Message::VehicleLock {
                                    vehicle_id: vehicle.id,
                                    locked: true,
                                });
                            }
                            continue;
                        }
                        if let Some(place) = player.awaiting {
                            if state.health == 0
                                || distance(&place, &state.position) > self.config.spawn_distance
                            {
                                continue;
                            }
                            player.awaiting = None;
                        }
                        // held: it is where it was held, or its sample isn't taken
                        if let Some((place, until)) = player.held {
                            if until.is_some_and(|until| now >= until) {
                                player.held = None;
                            } else if distance(&place, &state.position) > worlds::HELD_SLACK {
                                continue;
                            }
                        }
                        // the game hands the detonator to a player that threw a satchel charge
                        let held = if state.weapon == DETONATOR {
                            SATCHEL
                        } else {
                            state.weapon
                        };
                        if state.weapon != 0 && !player.weapons.contains(&held) {
                            self.stats.count(Violation::BadWeapon);
                            player.violations += 1;
                            if self.verbose && player.violations <= 3 {
                                println!(
                                    "server: player {} ({}): holds weapon {}, which it wasn't given",
                                    player.id, player.name, state.weapon
                                );
                            }
                            continue;
                        }
                        match check_state(&self.config, player.sample.as_ref(), &state, now) {
                            // overtaken on the way by a datagram sent after it
                            Ok(()) if stale => {
                                self.stats.overtaken += 1;
                                None
                            }
                            Ok(()) => {
                                // the seat it says it has or asks for is the server's to give
                                let seat = take_seat(
                                    &self.config,
                                    &mut self.vehicles,
                                    player,
                                    &state,
                                    &mut self.outbox,
                                    now,
                                );
                                if let Ok(lost) = seat {
                                    if let Some(loser) = lost {
                                        thrown_out = Some((loser, state.vehicle_id));
                                    }
                                    if !player.watches.is_empty() {
                                        let clock =
                                            now.duration_since(self.epoch).as_millis() as u32;
                                        reached
                                            .extend(worlds::reached(player, &state, sent, clock));
                                    }
                                    player.sample = Some((state, sent, now));
                                    // its own game can say it's hurt (a fall, a fire, a car), never healed
                                    if player.alive && state.health < player.health {
                                        player.health = state.health;
                                        died = player.health == 0;
                                    }
                                    // its armour too, once its game has shown it has what it was given
                                    if state.armour >= player.armour {
                                        player.armour_shown = true;
                                    } else if player.alive && player.armour_shown {
                                        player.armour = state.armour;
                                    }
                                } else {
                                    self.stats.seats_refused += 1;
                                    let told = player.last_refusal.map_or(false, |when| {
                                        now.duration_since(when) < Duration::from_millis(500)
                                    });
                                    if !told {
                                        player.last_refusal = Some(now);
                                        player.connection.queue_reliable(&Message::SeatRefused {
                                            vehicle_id: state.vehicle_id,
                                        });
                                    }
                                }
                                None
                            }
                            Err(violation) => Some(violation),
                        }
                    }
                }
                Message::Vehicles(samples) => {
                    let mut violation = None;
                    for (vehicle_id, mut state) in samples {
                        // what it says it tows is believed of another vehicle of the world, close behind it,
                        // with nobody at its wheel
                        if state.tow != 0 {
                            let believed = state.tow != vehicle_id
                                && self.vehicles.get(&state.tow).is_some_and(|towed| {
                                    towed.seats[0] == 0
                                        && distance(&towed.state.position, &state.position)
                                            <= TOW_REACH
                                });
                            if !believed {
                                state.tow = 0;
                            }
                        }
                        let Some(vehicle) = self.vehicles.get_mut(&vehicle_id) else {
                            continue; // gone since it was sent
                        };
                        if vehicle.owner != player.id {
                            self.stats.not_the_owner += 1; // crossed a change of hands
                            continue;
                        }
                        let same_sender = vehicle.stamped_by == player.id;
                        match check_vehicle(&self.config, Some(&*vehicle), &state, now) {
                            Ok(()) if same_sender && is_before(sent, vehicle.time_ms) => {
                                self.stats.overtaken += 1;
                            }
                            Ok(()) => {
                                if vehicle.state != state {
                                    vehicle.changed = tick;
                                }
                                let speed = length(&state.velocity);
                                if speed >= vehicle.peak.0
                                    || now.duration_since(vehicle.peak.1) > CRASH_MEMORY
                                {
                                    vehicle.peak = (speed, now);
                                }
                                vehicle.state = state;
                                // a new owner's first samples may be stamped before the last owner's: the
                                // vehicle's time never goes back
                                vehicle.time_ms = if is_before(sent, vehicle.time_ms) {
                                    vehicle.time_ms.wrapping_add(1)
                                } else {
                                    sent
                                };
                                vehicle.stamped_by = player.id;
                                vehicle.when = now;
                                if vehicle.given == player.id {
                                    worlds::record_frame(player, &vehicle.state, vehicle.time_ms);
                                }
                            }
                            Err(found) => violation = Some(found),
                        }
                    }
                    violation
                }
                Message::VehicleRegister {
                    token,
                    model,
                    state,
                } => {
                    player.registers_this_second += 1;
                    // near where it is, or where it was just put (a vehicle the server gave it)
                    let near = player
                        .sample
                        .map(|(own, _, _)| own.position)
                        .or(player.awaiting)
                        .map_or(false, |place| {
                            distance(&place, &state.position) <= self.config.seat_distance
                        });
                    // asked before, and the answer was late or lost on the client's side: the same vehicle
                    let named = self
                        .vehicles
                        .values()
                        .find(|vehicle| {
                            vehicle.registered_by == player.id && vehicle.token == token
                        })
                        .map(|vehicle| vehicle.id);
                    if player.registers_this_second > self.config.max_registers_per_second {
                        Some(Violation::TooManyMessages)
                    } else if let Some(vehicle_id) = named {
                        player
                            .connection
                            .queue_reliable(&Message::VehicleRegistered { token, vehicle_id });
                        None
                    } else if !VEHICLE_MODELS.contains(&model)
                        || !near
                        || check_vehicle(&self.config, None, &state, now).is_err()
                    {
                        Some(Violation::BadVehicle)
                    } else {
                        // one player's vehicles are limited: its oldest empty one makes room
                        let own: Vec<(u32, bool)> = self
                            .vehicles
                            .values()
                            .filter(|vehicle| vehicle.registered_by == player.id)
                            .map(|vehicle| (vehicle.id, vehicle.is_empty()))
                            .collect();
                        let mut room = own.len() < self.config.max_vehicles_per_player;
                        if !room {
                            let oldest = own
                                .iter()
                                .filter(|&&(_, empty)| empty)
                                .map(|&(id, _)| id)
                                .min();
                            if let Some(vehicle_id) = oldest {
                                self.vehicles.remove(&vehicle_id);
                                self.outbox
                                    .push((EVERYBODY, Message::VehicleGone { vehicle_id }));
                                room = true;
                            }
                        }
                        if room {
                            let vehicle_id = self.next_vehicle_id;
                            self.next_vehicle_id += 1;
                            self.vehicles.insert(
                                vehicle_id,
                                Vehicle {
                                    id: vehicle_id,
                                    model,
                                    owner: player.id,
                                    registered_by: player.id,
                                    token,
                                    state,
                                    time_ms: sent,
                                    stamped_by: player.id,
                                    when: now,
                                    changed: tick,
                                    last_hit: None,
                                    peak: (0.0, now),
                                    seats: [0; MAX_SEATS as usize],
                                    locked_by: 0,
                                    world: player.world,
                                    given: if std::mem::take(&mut player.mounting) {
                                        player.id
                                    } else {
                                        0
                                    },
                                },
                            );
                            self.stats.vehicles_registered += 1;
                            player
                                .connection
                                .queue_reliable(&Message::VehicleRegistered { token, vehicle_id });
                        }
                        None
                    }
                }
                Message::VehicleLock { vehicle_id, locked } => {
                    // the driver's to ask, and to undo wherever it is; everybody else is told it is locked,
                    // which is what their own games then make of its doors
                    // (only where the server lets a driver's game ask: `Config::driver_locks`)
                    let may = self.config.driver_locks
                        && self.vehicles.get(&vehicle_id).is_some_and(|vehicle| {
                            if locked {
                                vehicle.seats[0] == player.id && vehicle.locked_by == 0
                            } else {
                                vehicle.locked_by == player.id
                            }
                        });
                    if may {
                        lock_vehicle(
                            &mut self.vehicles,
                            &mut self.outbox,
                            vehicle_id,
                            locked.then_some(player.id),
                        );
                    }
                    None
                }
                Message::VehicleGone { vehicle_id } => {
                    // its game no longer has it: believed from its owner, and only of a vehicle nobody is in
                    let gone = self.vehicles.get(&vehicle_id).map_or(false, |vehicle| {
                        vehicle.owner == player.id
                            && vehicle
                                .seats
                                .iter()
                                .all(|&seat| seat == 0 || seat == player.id)
                    });
                    if gone {
                        self.vehicles.remove(&vehicle_id);
                        if player.seat.map_or(false, |(id, _)| id == vehicle_id) {
                            player.seat = None;
                        }
                        self.outbox
                            .push((EVERYBODY, Message::VehicleGone { vehicle_id }));
                    }
                    None
                }
                Message::Chat { text, .. } => {
                    // a few lines at once, then one every so often: more is dropped, and isn't cheating
                    let window = self.config.chat_window;
                    player
                        .chat_times
                        .retain(|when| now.duration_since(*when) < window);
                    let text = sao_core::proto::clean_chat(&text);
                    if text.is_empty() || player.chat_times.len() >= self.config.chat_lines {
                        self.stats.chat_refused += 1;
                    } else {
                        player.chat_times.push(now);
                        said.push(text);
                    }
                    None
                }
                Message::Signal { name, data } => {
                    // what a display script says to the gamemode: a click, a choice. Twenty a second, and JSON
                    player
                        .signal_times
                        .retain(|when| now.duration_since(*when) < Duration::from_secs(1));
                    if player.signal_times.len() < MAX_SIGNALS_A_SECOND
                        && !name.is_empty()
                        && name.len() <= 60
                    {
                        player.signal_times.push(now);
                        signals.push((name, data));
                    }
                    None
                }
                Message::Skin { skin, .. } => {
                    // one the game has, and not changed more than once a second
                    let often = player.last_skin.map_or(false, |when| {
                        now.duration_since(when) < Duration::from_secs(1)
                    });
                    if sao_core::proto::is_ped_model(skin) && !often {
                        player.last_skin = Some(now);
                        player.skin = skin;
                        new_skin = Some(skin);
                    }
                    None
                }
                Message::Pose { action, name, .. } => {
                    // its own to end, never to start
                    if action == 0 && name.is_empty() {
                        ended_pose = true;
                    }
                    None
                }
                Message::Stealth { victim, .. } => {
                    knifed = Some(victim);
                    None
                }
                Message::ScoresAsk => {
                    // answered twice a second at most
                    let often = player.last_scores.map_or(false, |when| {
                        now.duration_since(when) < Duration::from_millis(450)
                    });
                    if !often {
                        player.last_scores = Some(now);
                        asked_scores = true;
                    }
                    None
                }
                Message::Hurt { by, weapon } => {
                    player.hits_this_second += 1;
                    if player.hits_this_second > self.config.max_hits_per_second {
                        Some(Violation::TooManyMessages)
                    } else {
                        hurts.push((player.id, by, weapon));
                        None
                    }
                }
                Message::VehicleHit {
                    vehicle_id,
                    weapon,
                    part,
                    place,
                    ..
                } => {
                    player.hits_this_second += 1;
                    let known = self::weapon(weapon).map(|weapon| weapon.kind);
                    let holds = match known {
                        Some(Kind::Blast) => player.weapons.contains(&weapon),
                        Some(Kind::Bullet) => player
                            .sample
                            .map_or(false, |(state, _, _)| state.weapon == weapon),
                        _ => false,
                    };
                    if player.hits_this_second > self.config.max_hits_per_second {
                        Some(Violation::TooManyMessages)
                    } else if !holds || !place.iter().all(|v| v.is_finite()) {
                        Some(Violation::BadHit)
                    } else if player.awaiting.is_some()
                        || (!player.alive && known != Some(Kind::Blast))
                    {
                        self.stats.hits_refused += 1;
                        None
                    } else {
                        vehicle_hits.push((player.id, vehicle_id, weapon, part, place));
                        None
                    }
                }
                Message::VehicleCrash {
                    vehicle_id,
                    by,
                    time,
                    part,
                    place,
                    rotation,
                    push,
                    spin,
                } => {
                    player.crashes_this_second += 1;
                    let finite = place
                        .iter()
                        .chain(rotation.iter())
                        .chain(push.iter())
                        .chain(spin.iter())
                        .all(|v| v.is_finite());
                    if part > 1 || !finite {
                        Some(Violation::NotFinite)
                    } else {
                        if player.crashes_this_second > MAX_CRASHES_PER_SECOND {
                            self.stats.crashes_refused += 1;
                        } else {
                            crashes.push((
                                player.id, vehicle_id, by, time, part, place, rotation, push, spin,
                            ));
                        }
                        None
                    }
                }
                Message::Hit {
                    target,
                    weapon,
                    part,
                } => {
                    player.hits_this_second += 1;
                    let known = self::weapon(weapon);
                    // what it threw hurts after it has something else in its hands; the rest, while it holds it
                    let holds = match known.map(|weapon| weapon.kind) {
                        Some(Kind::Blast) => player.weapons.contains(&weapon),
                        Some(_) => player
                            .sample
                            .map_or(false, |(state, _, _)| state.weapon == weapon),
                        None => false,
                    };
                    if player.hits_this_second > self.config.max_hits_per_second {
                        Some(Violation::TooManyMessages)
                    } else if !holds || target == player.id {
                        Some(Violation::BadHit)
                    } else if player.awaiting.is_some()
                        || player.controls_off & sao_core::proto::controls::FIRE != 0
                        || (!player.alive && known.map(|weapon| weapon.kind) != Some(Kind::Blast))
                    {
                        // an honest game's hit can come just after its player died; what it threw while alive
                        // still blows up
                        self.stats.hits_refused += 1;
                        None
                    } else {
                        hits.push((player.id, target, weapon, part));
                        None
                    }
                }
                Message::Projectile {
                    weapon,
                    position,
                    velocity,
                    ..
                } => {
                    player.projectiles_this_second += 1;
                    let finite = position
                        .iter()
                        .chain(velocity.iter())
                        .all(|v| v.is_finite());
                    let given = if weapon == DETONATOR { SATCHEL } else { weapon };
                    if player.projectiles_this_second > self.config.max_projectiles_per_second {
                        Some(Violation::TooManyMessages)
                    } else if !finite || !is_thrown(given) || !player.weapons.contains(&given) {
                        Some(Violation::BadProjectile)
                    } else if player.awaiting.is_some() || (!player.alive && weapon != DETONATOR) {
                        // the charges it laid can be what killed it
                        self.stats.projectiles_refused += 1;
                        None
                    } else {
                        let speed = distance(&velocity, &[0.0; 3]);
                        let near = player.sample.map_or(false, |(state, _, _)| {
                            distance(&state.position, &position) <= self.config.projectile_distance
                        });
                        let allowed = if weapon == DETONATOR {
                            // its charges go off: they hurt from now
                            let laid = player.charges > 0;
                            player.charges = 0;
                            laid
                        } else {
                            near && speed <= MAX_PROJECTILE_SPEED && player.take_ammunition(weapon)
                        };
                        if allowed {
                            if weapon == SATCHEL {
                                player.charges += 1;
                            } else {
                                player.blast_until = Some(now + self.config.blast_time);
                            }
                            self.stats.projectiles += 1;
                            thrown.push(Message::Projectile {
                                player_id: player.id,
                                weapon,
                                position,
                                velocity,
                            });
                        } else {
                            self.stats.projectiles_refused += 1;
                        }
                        None
                    }
                }
                Message::Blast {
                    weapon, position, ..
                } => {
                    player.projectiles_this_second += 1;
                    let finite = position.iter().all(|v| v.is_finite());
                    if player.projectiles_this_second > self.config.max_projectiles_per_second {
                        Some(Violation::TooManyMessages)
                    } else if !finite || !is_thrown(weapon) || !player.weapons.contains(&weapon) {
                        Some(Violation::BadProjectile)
                    } else {
                        // where it went off is its game's to say, for a while after it threw, as far as the
                        // weapon reaches; it may have died of it meanwhile
                        let reach = self::weapon(weapon).map_or(0.0, |known| known.range)
                            + self.config.hit_slack;
                        let near = player.sample.map_or(false, |(state, _, _)| {
                            distance(&state.position, &position) <= reach
                        });
                        let thrown_lately = player.blast_until.map_or(false, |until| now <= until);
                        if near && thrown_lately {
                            player
                                .blasts
                                .retain(|(_, when)| now.duration_since(*when) < BLAST_FRESH);
                            player.blasts.push((position, now));
                            thrown.push(Message::Blast {
                                player_id: player.id,
                                weapon,
                                position,
                            });
                        } else {
                            self.stats.projectiles_refused += 1;
                        }
                        None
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
        let thrower = player.id;
        for (name, data) in signals {
            self.gamemode_signal(thrower, &name, &data);
        }
        for text in said {
            if let Some(command) = text.strip_prefix('/') {
                // a gamemode answers its players' commands; without one, the server's own for trying things
                if self.has_gamemode() {
                    self.gamemode_command(thrower, command);
                } else {
                    self.command(thrower, command, now);
                }
                continue;
            }
            self.gamemode_chat(thrower, &text);
            if self.verbose {
                println!("server: player {thrower} says: {text}");
            }
            self.stats.chat_lines += 1;
            self.outbox.push((
                EVERYBODY,
                Message::Chat {
                    player_id: thrower,
                    text,
                },
            ));
        }
        if let Some(skin) = new_skin {
            self.outbox.push((
                EVERYBODY,
                Message::Skin {
                    player_id: thrower,
                    skin,
                },
            ));
        }
        if asked_scores {
            let scores = self.scores(thrower);
            self.outbox.push((thrower, scores));
        }
        if ended_pose {
            self.set_pose(thrower, 0, 0, "", "");
        }
        if let Some(victim) = knifed {
            self.stealth(thrower, victim, now);
        }
        for (victim, by, weapon) in hurts {
            self.hurt(victim, by, weapon, now);
        }
        if let Some((loser, vehicle_id)) = thrown_out {
            // its seat is no longer its own: its game is told, and puts it on foot if it isn't yet
            self.stats.seats_taken += 1;
            if let Some(loser) = self.player_by_id(loser) {
                loser.seat = None;
                loser.last_refusal = Some(now);
                loser
                    .connection
                    .queue_reliable(&Message::SeatRefused { vehicle_id });
            }
        }
        for (watch, time) in reached {
            self.gamemode_reached(thrower, watch, time);
        }
        if died {
            let (killer, weapon) = self.credit(thrower, now);
            self.kill(thrower, killer, weapon, now);
        }
        // what it threw is shown by the games near enough to see it
        let range = self.config.vehicle_range;
        let world = self.world_of(thrower);
        for message in thrown {
            let (Message::Projectile { position, .. } | Message::Blast { position, .. }) = message
            else {
                continue;
            };
            for other in self.players.values_mut() {
                let near = other.sample.map_or(false, |(state, _, _)| {
                    distance(&state.position, &position) <= range
                });
                if other.id != thrower && near && other.world == world {
                    other.connection.queue_reliable(&message);
                }
            }
        }
        for (shooter, target, weapon, part) in hits {
            self.hit(shooter, target, weapon, part, now);
        }
        for (shooter, vehicle_id, weapon, part, place) in vehicle_hits {
            self.vehicle_hit(shooter, vehicle_id, weapon, part, place, now);
        }
        for (from, vehicle_id, by, time, part, place, rotation, push, spin) in crashes {
            self.vehicle_crash(
                from, vehicle_id, by, time, part, place, rotation, push, spin,
            );
        }
        self.flush_outbox();
    }

    /// Tells a player's game what the server has for it now (its health, armour and weapons), and puts it at
    /// `place` if there is one: what a command changed.
    fn put(&mut self, player_id: u16, place: Option<([f32; 3], f32)>) {
        let Some(player) = self.player_by_id(player_id) else {
            return;
        };
        let (position, heading) = place.unwrap_or_else(|| {
            player.sample.map_or(([0.0; 3], 0.0), |(state, _, _)| {
                (state.position, state.heading)
            })
        });
        if place.is_some() {
            player.awaiting = Some(position);
            player.sample = None;
            player.seat = None;
            player.jacking = None;
        }
        let weapons = player
            .weapons
            .iter()
            .map(|&held| {
                let hits = weapon(held).map_or(1, |weapon| weapon.hits_a_round.max(1));
                let left = player
                    .ammunition
                    .iter()
                    .find(|(of, _)| *of == held)
                    .map_or(0, |(_, left)| *left);
                (held, (left / hits).min(u16::MAX as u32) as u16)
            })
            .collect();
        player.connection.queue_reliable(&Message::Spawn {
            placed: place.is_some(),
            position,
            heading,
            health: player.health,
            armour: player.armour,
            weapons,
        });
    }

    /// Gives the player a weapon and its rounds, in place of what it had of it; its game is told at its next
    /// `put`. False for what isn't a weapon the server knows.
    fn give_weapon(&mut self, player_id: u16, held: u8, rounds: u32) -> bool {
        let Some(known) = weapon(held) else {
            return false;
        };
        let Some(player) = self.player_by_id(player_id) else {
            return false;
        };
        // last in the list: the one the game ends with in its hand's slot
        player.weapons.retain(|other| *other != held);
        if player.weapons.len() >= sao_core::proto::MAX_LOADOUT {
            player.weapons.remove(0);
        }
        player.weapons.push(held);
        let hits = rounds * known.hits_a_round.max(1);
        match player.ammunition.iter_mut().find(|(of, _)| *of == held) {
            Some((_, left)) => *left = hits,
            None => player.ammunition.push((held, hits)),
        }
        true
    }

    /// Makes it this time in the world now, for everybody.
    fn set_clock(&mut self, hour: u32, minute: u32) {
        // the clock runs from the server's start: the start that makes it this time now
        let length = self.config.clock_minute.max(Duration::from_millis(1));
        let run = (self.epoch.elapsed().as_millis() / length.as_millis() % 1440) as u32;
        let start = (hour * 60 + minute + 1440 - run) % 1440;
        self.config.clock_start = ((start / 60) as u8, (start % 60) as u8);
        let world = self.world();
        self.outbox.push((EVERYBODY, world));
    }

    /// A line of chat that started with a slash, without it: a command, answered to the player that gave it (a
    /// line of chat that is nobody's).
    fn command(&mut self, player_id: u16, line: &str, now: Instant) {
        const PLACES: [(&str, [f32; 3], f32); 10] = [
            ("grove", [2495.0, -1668.0, 13.4], 0.0),
            ("airport", [1600.0, -2494.0, 13.6], 4.71),
            ("sea", [720.0, -2000.0, 1.0], 3.14),
            ("beach", [340.0, -1800.0, 4.6], 3.14),
            ("downtown", [1480.0, -1740.0, 13.6], 0.0),
            ("sf", [-2026.0, 156.0, 28.9], 4.71),
            ("lv", [2027.0, 1343.0, 10.9], 4.71),
            ("chiliad", [-2330.0, -1640.0, 483.8], 3.14),
            ("tower", [1544.0, -1353.0, 330.5], 3.14),
            ("sky", [1544.0, -1500.0, 900.0], 3.14),
        ];
        const KIT: [u8; 8] = [8, 24, 25, 28, 31, 34, 35, 16];
        const HELP: &str = "/weapon <n> [rounds], /weapons, /heal, /armour [n], /kill, /tp <x y z | player | place>, \
                            /places, /pos, /time <h[:m]>, /weather <n>, /veh <model or name>, /skin <n>, /jetpack, /parachute, \
                            /action <name>, /anim <file> <name> [loop freeze moves upper], /stop";
        const ACTIONS: [&str; 16] = [
            "none", "jetpack", "handsup", "cuffed", "phone", "sit", "smoke", "beer", "wine",
            "sprunk", "dance1", "dance2", "dance3", "dance4", "carry", "piss",
        ];
        let mut words = line.split_whitespace();
        let name = words.next().unwrap_or("").to_lowercase();
        let rest: Vec<&str> = words.collect();
        let number = |index: usize| rest.get(index).and_then(|text| text.parse::<f32>().ok());
        let alive = self
            .player_by_id(player_id)
            .is_some_and(|player| player.alive);
        let answer: String = if !self.config.commands {
            "this server has no commands".into()
        } else if name == "help" || name == "aide" || name.is_empty() {
            HELP.into()
        } else if name == "places" {
            PLACES.map(|(name, _, _)| name).join(", ")
        } else if !alive {
            "not while dead".into()
        } else {
            match name.as_str() {
                "weapon" | "w" | "arme" => match number(0) {
                    Some(held) if held >= 0.0 && held < 256.0 => {
                        let rounds = number(1).map_or(500, |rounds| rounds.clamp(1.0, 9999.0) as u32);
                        if self.give_weapon(player_id, held as u8, rounds) {
                            self.put(player_id, None);
                            format!("weapon {}, {rounds} rounds", held as u8)
                        } else {
                            format!("{} isn't a weapon the server knows", held as u8)
                        }
                    }
                    _ => "/weapon <n> [rounds]: 24 pistol, 25 shotgun, 28 uzi, 31 M4, 34 sniper, 35 rocket, \
                          16 grenade, 18 molotov, 39 satchel, 37 flamethrower, 8 katana"
                        .into(),
                },
                "weapons" | "armes" | "kit" => {
                    for held in KIT {
                        self.give_weapon(player_id, held, 500);
                    }
                    self.put(player_id, None);
                    "a blade, a pistol, a shotgun, an uzi, an M4, a sniper rifle, rockets, grenades".into()
                }
                "parachute" | "para" => {
                    self.give_weapon(player_id, 46, 1);
                    self.put(player_id, None);
                    "a parachute: jump from high (/tp tower, /tp sky), fire opens it".into()
                }
                "heal" | "vie" | "armour" | "armure" | "armor" => {
                    let armour = name.starts_with("arm");
                    let amount = number(0).map_or(100.0, |amount| amount.clamp(0.0, 100.0)) as u8;
                    if let Some(player) = self.player_by_id(player_id) {
                        if armour {
                            player.armour = amount.min(FULL_ARMOUR);
                        } else {
                            player.health = FULL_HEALTH;
                        }
                    }
                    self.put(player_id, None);
                    if armour {
                        format!("armour {amount}")
                    } else {
                        "healed".into()
                    }
                }
                "stop" => {
                    self.set_pose(player_id, 0, 0, "", "");
                    "stopped".into()
                }
                "jetpack" | "action" | "handsup" | "cuffed" | "phone" | "sit" | "smoke" | "beer" | "wine"
                | "sprunk" | "dance1" | "dance2" | "dance3" | "dance4" | "carry" | "piss" => {
                    let wanted = if name == "action" {
                        rest.first().map_or(String::new(), |text| text.to_lowercase())
                    } else {
                        name.clone()
                    };
                    let known = ACTIONS
                        .iter()
                        .position(|action| *action == wanted)
                        .or_else(|| wanted.parse::<usize>().ok().filter(|n| *n < ACTIONS.len()));
                    match known {
                        Some(action) => {
                            // asked again, an action ends
                            let now_at = self.player_by_id(player_id).map_or(0, |player| player.pose.0);
                            let action = if now_at == action as u8 { 0 } else { action as u8 };
                            self.set_pose(player_id, action, 0, "", "");
                            ACTIONS[action as usize].into()
                        }
                        None => format!("/action <{}>", ACTIONS.join(" | ")),
                    }
                }
                "anim" => match (rest.first(), rest.get(1)) {
                    (Some(library), Some(anim)) if library.len() < 24 && anim.len() < 32 => {
                        use sao_core::proto::pose_flags;
                        let flags = rest[2..].iter().fold(0, |flags, word| {
                            flags
                                | match word.to_lowercase().as_str() {
                                    "loop" => pose_flags::LOOP,
                                    "freeze" => pose_flags::FREEZE,
                                    "moves" => pose_flags::MOVES,
                                    "upper" => pose_flags::UPPER_BODY,
                                    _ => 0,
                                }
                        });
                        self.set_pose(player_id, 0, flags, library, anim);
                        format!("{library} {anim}")
                    }
                    _ => "/anim <file> <name> [loop freeze moves upper], as /anim DANCING dnce_M_b loop".into(),
                },
                "kill" | "suicide" => {
                    self.kill(player_id, 0, 0, now);
                    "dead".into()
                }
                "pos" => match self.player_by_id(player_id).and_then(|player| player.sample) {
                    Some((state, _, _)) => format!(
                        "{:.1} {:.1} {:.1}, heading {:.2}",
                        state.position[0], state.position[1], state.position[2], state.heading
                    ),
                    None => "nowhere yet".into(),
                },
                "tp" | "goto" => {
                    let place = match (number(0), number(1), number(2)) {
                        (Some(x), Some(y), Some(z)) if [x, y, z].iter().all(|c| c.abs() < 20000.0) => {
                            Some(([x, y, z], 0.0))
                        }
                        _ => rest.first().and_then(|wanted| {
                            let wanted = wanted.to_lowercase();
                            PLACES
                                .iter()
                                .find(|(name, _, _)| *name == wanted)
                                .map(|&(_, position, heading)| (position, heading))
                                .or_else(|| {
                                    self.players
                                        .values()
                                        .filter(|other| other.id != player_id)
                                        .filter(|other| other.name.to_lowercase().starts_with(&wanted))
                                        .find_map(|other| other.sample)
                                        .map(|(state, _, _)| {
                                            let [x, y, z] = state.position;
                                            ([x + 1.5, y, z], state.heading)
                                        })
                                })
                        }),
                    };
                    match place {
                        Some(place) => {
                            self.put(player_id, Some(place));
                            format!("at {:.0} {:.0} {:.0}", place.0[0], place.0[1], place.0[2])
                        }
                        None => "/tp <x y z>, /tp <a player's name>, /tp <a place> (see /places)".into(),
                    }
                }
                "time" | "heure" => {
                    let mut parts = rest.first().unwrap_or(&"").split(':');
                    let hour = parts.next().and_then(|text| text.parse::<u32>().ok());
                    let minute = parts.next().map_or(Some(0), |text| text.parse::<u32>().ok());
                    match (hour, minute) {
                        (Some(hour), Some(minute)) if hour < 24 && minute < 60 => {
                            self.set_clock(hour, minute);
                            format!("{hour:02}:{minute:02}")
                        }
                        _ => "/time <hour[:minute]>".into(),
                    }
                }
                "weather" | "meteo" => match number(0) {
                    Some(weather) if weather >= 0.0 && weather <= sao_core::proto::MAX_WEATHER as f32 => {
                        self.config.weathers = vec![weather as u8];
                        let world = self.world();
                        self.outbox.push((EVERYBODY, world));
                        format!("weather {}", weather as u8)
                    }
                    _ => "/weather <n>: 1 sunny, 8 storm, 9 fog, 16 rain, 19 sandstorm".into(),
                },
                _ => format!("no command /{name}: {HELP}"),
            }
        };
        if self.verbose {
            println!("server: player {player_id} commands /{line}: {answer}");
        }
        self.outbox.push((
            player_id,
            Message::Chat {
                player_id: 0,
                text: answer,
            },
        ));
    }

    fn player_by_id(&mut self, player_id: u16) -> Option<&mut Player> {
        self.players
            .values_mut()
            .find(|player| player.id == player_id)
    }

    /// A weapon of `shooter`'s hit `target` in the shooter's game: the target loses what that weapon takes, from
    /// its armour first, if the weapon can have made that hit (its ammunition, how fast it hits, a blast only
    /// after something was thrown), the two are within its range of each other as the server has them, and the
    /// target is alive.
    /// A bullet or a blast of `shooter`'s on a vehicle: checked as one on a player is, and passed on to the game
    /// that simulates the vehicle, which takes it.
    fn vehicle_hit(
        &mut self,
        shooter: u16,
        vehicle_id: u32,
        weapon: u8,
        part: u8,
        place: [f32; 3],
        now: Instant,
    ) {
        let Some(known) = self::weapon(weapon) else {
            return;
        };
        if self.vehicles.get(&vehicle_id).map(|vehicle| vehicle.world)
            != Some(self.world_of(shooter))
        {
            return;
        }
        let seat_weapons = self.config.seat_weapons.clone();
        let from = self.player_by_id(shooter).and_then(|player| {
            let blast = known.kind == Kind::Blast;
            // a blast takes no ammunition and no time of its own: the throw did
            let can = if blast {
                player.blast_until.map_or(false, |until| now <= until)
            } else {
                player.take_fire(known.rate, now)
                    && (known.hits_a_round == 0 || player.take_ammunition(weapon))
            };
            let state = player.sample.map(|(state, _, _)| state)?;
            let seated = state.flags & state_flags::VEHICLE != 0;
            let fits = !seated || blast || seat_weapons.contains(&weapon);
            (can && fits).then(|| (state.position, player.blasts.clone()))
        });
        let reach = known.range + self.config.hit_slack;
        let found = self.vehicles.get_mut(&vehicle_id).and_then(|vehicle| {
            let (from, blasts) = from?;
            let at = vehicle.state.position;
            let near = distance(&from, &at) <= reach && distance(&place, &at) <= VEHICLE_REACH;
            // a blast takes what the game's takes from a vehicle: all of it up close
            let damage = match known.kind {
                Kind::Bullet => known.damage as f32,
                Kind::Blast => {
                    blast_strength(&blasts, blast_radius(weapon), &at, VEHICLE_REACH / 4.0, now)
                        * VEHICLE_BLAST_DAMAGE
                }
                Kind::Melee => 0.0,
            };
            (near && damage >= 1.0 && vehicle.owner != 0 && vehicle.owner != shooter).then(|| {
                vehicle.last_hit = Some((shooter, now));
                (vehicle.owner, damage as u16)
            })
        });
        let Some((owner, damage)) = found else {
            self.stats.hits_refused += 1;
            return;
        };
        if let Some(owner) = self.player_by_id(owner) {
            owner.connection.queue_reliable(&Message::VehicleHit {
                vehicle_id,
                player_id: shooter,
                weapon,
                part,
                damage,
                place,
            });
        }
        self.stats.vehicle_hits += 1;
    }

    /// `from`'s game says its vehicle `by` crashed with `vehicle_id`, another player's, and what that did to it.
    /// One game deciding a crash for both is what keeps the two games' crashes the same; what it says is passed
    /// on to the other's owner only if it can be so: `by` is `from`'s and `vehicle_id` somebody else's, in the
    /// same world, close to each other as the server has them, and the change is no more than a crash at the
    /// speeds the two were moving at can give. How the crash left it (`part` 1) is where it is put: no further
    /// than `CRASH_LEFT_REACH` from where its own game last had it, moving no faster than the same bound.
    #[allow(clippy::too_many_arguments)]
    fn vehicle_crash(
        &mut self,
        from: u16,
        vehicle_id: u32,
        by: u32,
        time: u32,
        part: u8,
        place: [f32; 3],
        rotation: [f32; 4],
        push: [f32; 3],
        spin: [f32; 3],
    ) {
        let found = match (self.vehicles.get(&by), self.vehicles.get(&vehicle_id)) {
            (Some(hitter), Some(hit))
                if hitter.owner == from
                    && hit.owner != 0
                    && hit.owner != from
                    && hitter.world == hit.world =>
            {
                let near = distance(&hitter.state.position, &hit.state.position) <= CRASH_REACH;
                let most = (2.0 * (hitter.peak.0 + hit.peak.0) + CRASH_SLACK).min(MAX_CRASH_PUSH);
                // how the crash left it: where it can have got to since, as a vehicle can be turned
                let turned = rotation.iter().map(|v| v * v).sum::<f32>().sqrt();
                let left = part == 0
                    || (distance(&place, &hit.state.position) <= CRASH_LEFT_REACH
                        && (0.9..=1.1).contains(&turned));
                (near && left && length(&push) <= most && length(&spin) <= MAX_CRASH_SPIN)
                    .then_some(hit.owner)
            }
            _ => None,
        };
        let Some(owner) = found else {
            self.stats.crashes_refused += 1;
            return;
        };
        if let Some(owner) = self.player_by_id(owner) {
            owner.connection.queue_reliable(&Message::VehicleCrash {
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
        self.stats.crashes += 1;
    }

    /// Who a player's death in its own game is the doing of: the player whose fire or gas was hurting it, or
    /// whose bullet or blast last hit the vehicle it sits in; and the weapon. (0, 0) for nobody.
    fn credit(&mut self, player_id: u16, now: Instant) -> (u16, u8) {
        let time = self.config.credit_time;
        let Some(player) = self.player_by_id(player_id) else {
            return (0, 0);
        };
        if let Some((by, weapon, when)) = player.hurt_by {
            if now.duration_since(when) <= time {
                return (by, weapon);
            }
        }
        let seat = player.sample.and_then(|(state, _, _)| {
            (state.flags & state_flags::VEHICLE != 0).then_some(state.vehicle_id)
        });
        let hit = seat
            .and_then(|vehicle_id| self.vehicles.get(&vehicle_id))
            .and_then(|vehicle| vehicle.last_hit);
        match hit {
            Some((by, when)) if by != player_id && now.duration_since(when) <= time => {
                (by, VEHICLE_EXPLOSION)
            }
            _ => (0, 0),
        }
    }

    /// What is hurting `victim` in its own game is `by`'s, it says: believed if that player is near and was given
    /// such a weapon.
    fn hurt(&mut self, victim: u16, by: u16, weapon: u8, now: Instant) {
        let range = self.config.vehicle_range;
        // the game names all fire as the flamethrower's: a molotov's is told so too
        let mut weapon = weapon;
        let from = self.player_by_id(by).and_then(|player| {
            if weapon == 37 && !player.weapons.contains(&37) {
                weapon = 18;
            }
            let has = player.weapons.contains(&weapon) && is_lingering(weapon);
            let state = player.sample.map(|(state, _, _)| state)?;
            (has && by != victim).then_some(state.position)
        });
        let Some(player) = self.player_by_id(victim) else {
            return;
        };
        let near = match (from, player.sample) {
            (Some(from), Some((state, _, _))) => distance(&from, &state.position) <= range,
            _ => false,
        };
        if near && player.alive {
            player.hurt_by = Some((by, weapon, now));
        }
    }

    fn hit(&mut self, shooter: u16, target: u16, weapon: u8, part: u8, now: Instant) {
        let Some(known) = self::weapon(weapon) else {
            return;
        };
        if self.world_of(shooter) != self.world_of(target) {
            return;
        }
        let slack = match known.kind {
            Kind::Melee => self.config.melee_slack,
            Kind::Bullet | Kind::Blast => self.config.hit_slack,
        };
        let seat_weapons = self.config.seat_weapons.clone();
        let from = self.player_by_id(shooter).and_then(|player| {
            let blast = known.kind == Kind::Blast;
            let can = (!blast || player.blast_until.map_or(false, |until| now <= until))
                && player.take_fire(known.rate, now)
                && (known.hits_a_round == 0 || player.take_ammunition(weapon));
            let state = player.sample.map(|(state, _, _)| state)?;
            // from a seat, with the guns that can be fired from one
            let seated = state.flags & state_flags::VEHICLE != 0;
            let fits = !seated || known.kind != Kind::Bullet || seat_weapons.contains(&weapon);
            (can && fits).then(|| (state.position, player.blasts.clone()))
        });
        let (from, blasts) = match from {
            Some((from, blasts)) => (Some(from), blasts),
            None => (None, Vec::new()),
        };
        let head = self.config.head_damage;
        let reach = known.range + slack;
        let Some(victim) = self.player_by_id(target) else {
            self.stats.hits_refused += 1;
            return;
        };
        let near = match (from, victim.sample) {
            (Some(from), Some((state, _, _))) => distance(&from, &state.position) <= reach,
            _ => false,
        };
        if !victim.alive || victim.awaiting.is_some() || !near {
            self.stats.hits_refused += 1;
            return;
        }
        // a bullet in the head takes more; a blast takes less the further it was, as the game's does
        let scale = match known.kind {
            Kind::Bullet if part == sao_core::proto::PART_HEAD => head,
            Kind::Blast => victim.sample.map_or(0.0, |(state, _, _)| {
                blast_strength(&blasts, blast_radius(weapon), &state.position, 0.0, now)
            }),
            _ => 1.0,
        };
        let damage = (known.damage as f32 * scale).round().clamp(0.0, 255.0) as u8;
        if damage == 0 {
            self.stats.hits_refused += 1;
            return;
        }
        let absorbed = victim.armour.min(damage);
        victim.armour -= absorbed;
        victim.health = victim.health.saturating_sub(damage - absorbed);
        let (health, armour) = (victim.health, victim.armour);
        victim.connection.queue_reliable(&Message::Health {
            health,
            armour,
            by: shooter,
            weapon,
            part: if matches!(known.kind, Kind::Bullet) {
                part
            } else {
                0
            },
        });
        self.stats.hits += 1;
        if health == 0 {
            self.kill(target, shooter, weapon, now);
        }
    }

    /// The scores as `asker` is sent them: the first players by kills (then by fewer deaths), and its own line.
    fn scores(&self, asker: u16) -> Message {
        use sao_core::proto::{ScoreRow, MAX_SCORE_ROWS};
        let mut rows: Vec<ScoreRow> = self
            .players
            .values()
            .map(|player| ScoreRow {
                player_id: player.id,
                kills: player.kills,
                deaths: player.deaths,
                ping_ms: player.connection.round_trip_ms.unwrap_or(0.0).min(65535.0) as u16,
            })
            .collect();
        rows.sort_by_key(|row| (std::cmp::Reverse(row.kills), row.deaths, row.player_id));
        let total = rows.len().min(u16::MAX as usize) as u16;
        let own = rows.iter().position(|row| row.player_id == asker);
        if let Some(own) = own.filter(|&own| own >= MAX_SCORE_ROWS) {
            rows.swap(MAX_SCORE_ROWS - 1, own);
        }
        rows.truncate(MAX_SCORE_ROWS);
        Message::Scores { total, rows }
    }

    /// The player is dead from now, and put back in the world after the delay. Everybody is told.
    /// What a player is at from now: told to everybody, and kept for those that join while it lasts (an
    /// animation played once isn't kept).
    fn set_pose(&mut self, player_id: u16, action: u8, flags: u8, library: &str, name: &str) {
        use sao_core::proto::pose_flags;
        let Some(player) = self.player_by_id(player_id) else {
            return;
        };
        let lasts = flags & (pose_flags::LOOP | pose_flags::FREEZE) != 0 && !name.is_empty();
        let kept = if lasts {
            (action, flags, library.to_string(), name.to_string())
        } else {
            (action, 0, String::new(), String::new())
        };
        if player.pose == kept && name.is_empty() {
            return;
        }
        player.pose = kept;
        self.outbox.push((
            EVERYBODY,
            Message::Pose {
                player_id,
                action,
                flags,
                library: library.to_string(),
                name: name.to_string(),
            },
        ));
    }

    /// `killer`'s game says it takes a knife to `victim` from behind: if it holds one and they are within reach
    /// as the server has them, both on foot and alive, everybody is told and the victim dies of it once it
    /// has been played.
    fn stealth(&mut self, killer: u16, victim: u16, now: Instant) {
        if self.world_of(killer) != self.world_of(victim) {
            return;
        }
        let place = |server: &mut Self, id: u16| {
            server
                .player_by_id(id)
                .filter(|player| player.alive && player.seat.is_none() && player.stealth.is_none())
                .and_then(|player| player.sample.map(|(state, _, _)| state.position))
        };
        let holds = self
            .player_by_id(killer)
            .is_some_and(|player| player.weapons.contains(&KNIFE));
        let (Some(from), Some(to)) = (place(self, killer), place(self, victim)) else {
            return;
        };
        let apart = (0..3)
            .map(|i| (from[i] - to[i]).powi(2))
            .sum::<f32>()
            .sqrt();
        if !holds || killer == victim || apart > STEALTH_REACH {
            self.stats.hits_refused += 1;
            return;
        }
        if let Some(player) = self.player_by_id(victim) {
            player.stealth = Some((now + STEALTH_TIME, killer));
        }
        self.outbox
            .push((EVERYBODY, Message::Stealth { killer, victim }));
    }

    /// Tells each player where some of the others are on the map, a few at a time and in turn: for the players
    /// too far from it to be sent as they move.
    fn tell_far(&mut self) {
        let places: Vec<(u16, i16, i16, u32)> = self
            .players
            .values()
            .filter(|player| player.alive)
            .filter_map(|player| {
                player.sample.map(|(state, _, _)| {
                    let whole = |value: f32| value.clamp(-32000.0, 32000.0) as i16;
                    (
                        player.id,
                        whole(state.position[0]),
                        whole(state.position[1]),
                        player.world,
                    )
                })
            })
            .collect();
        if places.len() < 2 {
            return;
        }
        for player in self.players.values_mut() {
            let count = places.len().min(sao_core::proto::MAX_FAR);
            let players = (0..count)
                .map(|index| places[(player.far_from + index) % places.len()])
                .filter(|(id, _, _, world)| *id != player.id && *world == player.world)
                .map(|(id, x, y, _)| (id, x, y))
                .collect();
            player.far_from = (player.far_from + count) % places.len();
            player.connection.queue_reliable(&Message::Far { players });
        }
    }

    /// The gamemode's: puts the player back in the world now, alive and whole, at `at` or as a respawn would.
    pub(crate) fn respawn(&mut self, player_id: u16, at: Option<([f32; 3], f32)>) -> bool {
        let turn = self.stats.spawns;
        let Some(player) = self
            .players
            .values_mut()
            .find(|player| player.id == player_id)
        else {
            return false;
        };
        let place = at.or(player
            .sample
            .map(|(state, _, _)| (state.position, state.heading)));
        spawn_at(
            &self.config,
            &self.vehicles,
            player,
            place,
            turn,
            at.is_some(),
        );
        self.stats.spawns += 1;
        self.gamemode_spawned(player_id);
        true
    }

    fn kill(&mut self, player_id: u16, killer: u16, weapon: u8, now: Instant) {
        self.set_pose(player_id, 0, 0, "", "");
        let delay = self.config.respawn_delay;
        let Some(player) = self.player_by_id(player_id) else {
            return;
        };
        if !player.alive {
            return;
        }
        player.alive = false;
        player.health = 0;
        player.respawn_at = Some(now + delay);
        player.deaths = player.deaths.saturating_add(1);
        if killer != 0 && killer != player_id {
            if let Some(killer) = self.player_by_id(killer) {
                killer.kills = killer.kills.saturating_add(1);
            }
        }
        self.stats.deaths += 1;
        if self.verbose {
            println!("server: player {player_id} died, by player {killer}'s weapon {weapon}");
        }
        self.gamemode_died(player_id, killer, weapon);
        self.outbox.push((
            EVERYBODY,
            Message::Death {
                player_id,
                killer,
                weapon,
            },
        ));
    }

    /// Gives each vehicle the owner it should have: its driver's game; or the game of the vehicle that tows it; or
    /// the owner it has, while that player is near; or the nearest player's; or nobody's. The one that owned it
    /// and the one that does are told.
    fn settle_owners(&mut self) {
        let everybody: Vec<(u16, [f32; 3], u32)> = self
            .players
            .values()
            .filter_map(|player| {
                player
                    .sample
                    .map(|(state, _, _)| (player.id, state.position, player.world))
            })
            .collect();
        let keep = self.config.owner_distance;
        let mut places: Vec<(u16, [f32; 3])> = Vec::with_capacity(everybody.len());
        // a towed vehicle is simulated with the one that tows it: the two are one thing to the game
        let towed: HashMap<u32, u16> = self
            .vehicles
            .values()
            .filter(|vehicle| vehicle.state.tow != 0 && vehicle.owner != 0)
            .map(|vehicle| (vehicle.state.tow, vehicle.owner))
            .collect();
        for vehicle in self.vehicles.values_mut() {
            // a vehicle is its world's players' to simulate
            places.clear();
            places.extend(
                everybody
                    .iter()
                    .filter(|&&(_, _, world)| world == vehicle.world)
                    .map(|&(id, at, _)| (id, at)),
            );
            let place = vehicle.state.position;
            let near = |player_id: u16| {
                places
                    .iter()
                    .find(|&&(id, _)| id == player_id)
                    .map_or(false, |(_, at)| distance(at, &place) <= keep)
            };
            let driver = vehicle.seats[0];
            let owner = if driver != 0 && places.iter().any(|&(id, _)| id == driver) {
                driver
            } else if let Some(&puller) = towed.get(&vehicle.id) {
                puller
            } else if vehicle.owner != 0 && near(vehicle.owner) {
                vehicle.owner
            } else {
                places
                    .iter()
                    .map(|&(id, at)| (distance(&at, &place), id))
                    .filter(|&(far, _)| far <= keep)
                    .min_by(|a, b| a.0.total_cmp(&b.0))
                    .map_or(0, |(_, id)| id)
            };
            if owner != vehicle.owner {
                let message = Message::VehicleOwner {
                    vehicle_id: vehicle.id,
                    owner,
                };
                if vehicle.owner != 0 {
                    self.outbox.push((vehicle.owner, message.clone()));
                }
                if owner != 0 {
                    self.outbox.push((owner, message));
                }
                vehicle.owner = owner;
            }
        }
    }

    fn remove_player(&mut self, connection_id: u32, why: &str) {
        let Some(player) = self.players.remove(&connection_id) else {
            return;
        };
        self.gamemode_left(player.id, why);
        // the vehicle the server gave it goes with it
        self.take_given(player.id);
        // its seat is free, and its vehicles are nobody's until the next settling
        for vehicle in self.vehicles.values_mut() {
            for seat in vehicle.seats.iter_mut() {
                if *seat == player.id {
                    *seat = 0;
                }
            }
            if vehicle.owner == player.id {
                vehicle.owner = 0;
            }
            if vehicle.registered_by == player.id {
                vehicle.registered_by = 0;
            }
            // what it locked is open again: nobody is left to unlock it
            if vehicle.locked_by == player.id {
                vehicle.locked_by = 0;
                self.outbox.push((
                    EVERYBODY,
                    Message::VehicleLock {
                        vehicle_id: vehicle.id,
                        locked: false,
                    },
                ));
            }
        }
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
        // the dead whose time has come are put back in the world
        let mut back = Vec::new();
        for player in self.players.values_mut() {
            if player.respawn_at.map_or(false, |when| now >= when) {
                let at = player
                    .sample
                    .map(|(state, _, _)| (state.position, state.heading));
                spawn(&self.config, &self.vehicles, player, at, self.stats.spawns);
                self.stats.spawns += 1;
                back.push(player.id);
            }
        }
        for player_id in back {
            self.gamemode_spawned(player_id);
        }
        self.settle_owners();
        self.flush_outbox();
        let vehicles: Vec<&Vehicle> = self.vehicles.values().collect();
        let vehicle_budget = self.config.vehicle_budget;
        let vehicle_range = self.config.vehicle_range;
        let mut ranked_vehicles: Vec<(f32, usize)> = Vec::with_capacity(vehicles.len());

        // everybody's last sample, once, for every client's choice below
        let (samples, worlds): (Vec<SnapshotEntry>, Vec<u32>) = self
            .players
            .values()
            .filter_map(|player| {
                player.sample.map(|(mut state, time_ms, _)| {
                    // a player's health is the server's to say, not its game's
                    state.health = player.health;
                    state.armour = player.armour;
                    (
                        SnapshotEntry {
                            player_id: player.id,
                            time_ms,
                            state,
                        },
                        player.world,
                    )
                })
            })
            .unzip();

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
                if entry.player_id == player.id || worlds[index] != player.world {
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
            // the vehicles this client doesn't simulate, within range: one that hasn't changed since it was sent
            // is sent again once a second
            ranked_vehicles.clear();
            let own_id = player.id;
            for (index, vehicle) in vehicles.iter().enumerate() {
                if vehicle.owner == own_id || vehicle.world != player.world {
                    continue;
                }
                let far = own_position
                    .map_or(0.0, |position| distance(&position, &vehicle.state.position));
                if far > vehicle_range {
                    continue;
                }
                let sent = player
                    .vehicle_last_sent
                    .get(&vehicle.id)
                    .copied()
                    .unwrap_or(0);
                let waited = tick - sent;
                if sent >= vehicle.changed && sent != 0 && waited < TICK_RATE as u64 {
                    continue;
                }
                ranked_vehicles.push((waited as f32 / (1.0 + far / priority_distance), index));
            }
            ranked_vehicles.sort_unstable_by(|a, b| b.0.total_cmp(&a.0));
            let vehicle_last_sent = &mut player.vehicle_last_sent;
            let last_sent = &mut player.last_sent;
            let datagram = player.connection.build_datagram(now, clock, |space| {
                // the vehicles first: there are few, and a player in one is drawn in it
                let vehicle_room = space
                    .min(vehicle_budget)
                    .saturating_sub(MESSAGE_HEADER_LENGTH + 1);
                let vehicle_count = (vehicle_room / VehicleEntry::WIRE_LENGTH)
                    .min(ranked_vehicles.len())
                    .min(MAX_VEHICLE_ENTRIES);
                let mut messages = Vec::with_capacity(2);
                let mut space = space;
                if vehicle_count > 0 {
                    let entries: Vec<VehicleEntry> = ranked_vehicles[..vehicle_count]
                        .iter()
                        .map(|&(_, index)| {
                            let vehicle = vehicles[index];
                            vehicle_last_sent.insert(vehicle.id, tick);
                            VehicleEntry {
                                vehicle_id: vehicle.id,
                                time_ms: vehicle.time_ms,
                                model: vehicle.model,
                                owner: vehicle.owner,
                                state: vehicle.state,
                            }
                        })
                        .collect();
                    space = space.saturating_sub(
                        MESSAGE_HEADER_LENGTH + 1 + vehicle_count * VehicleEntry::WIRE_LENGTH,
                    );
                    messages.push(Message::VehicleSnapshot(entries));
                }
                let room = space.min(budget).saturating_sub(SNAPSHOT_HEADER_LENGTH);
                // as many as could fit if all were the shortest, the most urgent first; then those that do fit
                let most = (room / SnapshotEntry::WIRE_LENGTH)
                    .min(ranked.len())
                    .min(MAX_SNAPSHOT_ENTRIES);
                if most == 0 {
                    return messages;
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
                messages.push(Message::Snapshot(entries));
                messages
            });
            outgoing.push((player.address, datagram));
            // a backlog on the reliable lane (a gamemode's screens and images for a player that joins) goes out
            // faster than one datagram a tick
            for _ in 0..BACKLOG_DATAGRAMS {
                if !player.connection.has_unsent() {
                    break;
                }
                let more = player.connection.build_datagram(now, clock, |_| Vec::new());
                outgoing.push((player.address, more));
            }
        }
        for (address, datagram) in outgoing {
            self.send(address, &datagram);
        }
    }
}
