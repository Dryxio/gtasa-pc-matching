//! The C interface the game's client module calls (`mp/core/include/mp_core.h` declares the same). Every function
//! takes a null handle without harm, and none blocks.

use std::ffi::{c_char, CStr};

use crate::client::{Client, PlayerEvent, RemoteVehicle, Status, VehicleEvent};
use crate::proto::{PlayerState, VehicleState, MAX_LOADOUT};

/// `MpStatus` in mp_core.h
const STATUS_CONNECTING: i32 = 0;
const STATUS_CONNECTED: i32 = 1;
const STATUS_TIMED_OUT: i32 = 2;
const STATUS_REJECTED: i32 = 3;
const STATUS_PROTOCOL_ERROR: i32 = 4;

/// `MpRemotePlayer` in mp_core.h
#[repr(C)]
pub struct MpRemotePlayer {
    pub id: u16,
    /// 1 when `state` and `time_ms` hold a sample
    pub has_state: u16,
    /// the server's time of the sample
    pub time_ms: u32,
    pub state: PlayerState,
    /// UTF-8, always ended by a 0
    pub name: [c_char; 64],
    /// what it looks like: a ped's model
    pub skin: u16,
    pub pose: MpPose,
    /// 1 when `far` holds where it is on the map, said not long ago
    pub has_far: u16,
    pub far: [f32; 2],
    /// what it goes through (`proto::collisions`' bits)
    pub collisions: u16,
}

/// `MpPose` in mp_core.h
#[repr(C)]
#[derive(Clone, Copy)]
pub struct MpPose {
    pub action: u8,
    pub flags: u8,
    pub serial: u16,
    pub library: [c_char; 24],
    pub name: [c_char; 32],
}

fn pose_of(pose: &crate::client::Pose) -> MpPose {
    let mut written = MpPose {
        action: pose.action,
        flags: pose.flags,
        serial: pose.serial,
        library: [0; 24],
        name: [0; 32],
    };
    for (to, from) in written
        .library
        .iter_mut()
        .take(23)
        .zip(pose.library.bytes())
    {
        *to = from as c_char;
    }
    for (to, from) in written.name.iter_mut().take(31).zip(pose.name.bytes()) {
        *to = from as c_char;
    }
    written
}

/// What the server last said this client's player is at.
///
/// # Safety
/// As `mp_core_client_free`; `out` points to an `MpPose`.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_own_pose(client: *const Client, out: *mut MpPose) {
    if let (Some(client), false) = (client.as_ref(), out.is_null()) {
        out.write(pose_of(client.own_pose()));
    }
}

/// This client's player ended what it was at by itself.
///
/// # Safety
/// As `mp_core_client_free`.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_end_pose(client: *mut Client) {
    if let Some(client) = client.as_mut() {
        client.end_pose();
    }
}

/// This client's player takes a knife to `victim` from behind.
///
/// # Safety
/// As `mp_core_client_free`.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_stealth(client: *mut Client, victim: u16) {
    if let Some(client) = client.as_mut() {
        client.stealth(victim);
    }
}

/// `MpScore` in mp_core.h
#[repr(C)]
pub struct MpScore {
    pub id: u16,
    pub kills: u16,
    pub deaths: u16,
    pub ping_ms: u16,
    pub name: [c_char; 64],
}

/// # Safety
/// `address` and `name` are null or point to 0-ended strings.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_new(
    address: *const c_char,
    name: *const c_char,
) -> *mut Client {
    if address.is_null() {
        return std::ptr::null_mut();
    }
    let Ok(address) = CStr::from_ptr(address).to_str() else {
        return std::ptr::null_mut();
    };
    let name = if name.is_null() {
        ""
    } else {
        CStr::from_ptr(name).to_str().unwrap_or("")
    };
    match Client::connect(address, name) {
        Ok(client) => Box::into_raw(Box::new(client)),
        Err(_) => std::ptr::null_mut(),
    }
}

/// As `mp_core_client_new`, as the player whose identity is kept in the file `identity` (made there the first
/// time). Null, too, if the file can't be read or written.
///
/// # Safety
/// `address`, `name` and `identity` are null or valid C strings.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_new_as(
    address: *const c_char,
    name: *const c_char,
    identity: *const c_char,
) -> *mut Client {
    if address.is_null() || identity.is_null() {
        return std::ptr::null_mut();
    }
    let (Ok(address), Ok(identity)) = (
        CStr::from_ptr(address).to_str(),
        CStr::from_ptr(identity).to_str(),
    ) else {
        return std::ptr::null_mut();
    };
    let name = if name.is_null() {
        ""
    } else {
        CStr::from_ptr(name).to_str().unwrap_or("")
    };
    let Ok(identity) = crate::crypto::load_identity(std::path::Path::new(identity)) else {
        return std::ptr::null_mut();
    };
    match Client::connect_as(address, name, Some(identity)) {
        Ok(client) => Box::into_raw(Box::new(client)),
        Err(_) => std::ptr::null_mut(),
    }
}

/// # Safety
/// `client` is null or came from `mp_core_client_new` and hasn't been freed.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_free(client: *mut Client) {
    if !client.is_null() {
        drop(Box::from_raw(client));
    }
}

/// # Safety
/// As `mp_core_client_free`.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_update(client: *mut Client) {
    if let Some(client) = client.as_mut() {
        client.update();
    }
}

/// # Safety
/// As `mp_core_client_free`.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_status(client: *const Client) -> i32 {
    match client.as_ref().map(Client::status) {
        Some(Status::Connecting) => STATUS_CONNECTING,
        Some(Status::Connected) => STATUS_CONNECTED,
        Some(Status::TimedOut) | None => STATUS_TIMED_OUT,
        Some(Status::Rejected(_)) => STATUS_REJECTED,
        Some(Status::ProtocolError) => STATUS_PROTOCOL_ERROR,
    }
}

/// This client's id on the server, or -1 before the server's welcome.
///
/// # Safety
/// As `mp_core_client_free`.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_player_id(client: *const Client) -> i32 {
    client
        .as_ref()
        .and_then(Client::player_id)
        .map_or(-1, i32::from)
}

/// The round trip to the server in milliseconds, or -1 before it's measured.
///
/// # Safety
/// As `mp_core_client_free`.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_round_trip_ms(client: *const Client) -> f32 {
    client
        .as_ref()
        .and_then(Client::round_trip_ms)
        .unwrap_or(-1.0)
}

/// The server's clock now in milliseconds, or -1 before it's measured. Samples are stamped with it.
///
/// # Safety
/// As `mp_core_client_free`.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_server_time_ms(client: *const Client) -> i64 {
    client
        .as_ref()
        .and_then(Client::server_time_ms)
        .map_or(-1, i64::from)
}

/// # Safety
/// As `mp_core_client_free`; `state` is null or points to a `PlayerState`.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_set_state(client: *mut Client, state: *const PlayerState) {
    if let (Some(client), Some(state)) = (client.as_mut(), state.as_ref()) {
        client.set_state(*state);
    }
}

/// Copies up to `capacity` remote players into `out` and returns how many there are in all.
///
/// # Safety
/// As `mp_core_client_free`; `out` is null or points to `capacity` `MpRemotePlayer`s.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_remotes(
    client: *const Client,
    out: *mut MpRemotePlayer,
    capacity: usize,
) -> usize {
    let Some(client) = client.as_ref() else {
        return 0;
    };
    if !out.is_null() {
        for (index, remote) in client.remotes().take(capacity).enumerate() {
            let mut name = [0 as c_char; 64];
            for (target, byte) in name.iter_mut().zip(remote.name.bytes().take(63)) {
                *target = byte as c_char;
            }
            let (state, time_ms) = remote.sample.unwrap_or_default();
            out.add(index).write(MpRemotePlayer {
                id: remote.id,
                has_state: remote.sample.is_some() as u16,
                time_ms,
                state,
                name,
                skin: remote.skin,
                pose: pose_of(&remote.pose),
                has_far: remote
                    .far
                    .is_some_and(|(_, when)| when.elapsed() < std::time::Duration::from_secs(20))
                    as u16,
                far: remote.far.map_or([0.0; 2], |(place, _)| place),
                collisions: remote.collisions as u16,
            });
        }
    }
    client.remote_count()
}

/// `MpRemoteVehicle` in mp_core.h
#[repr(C)]
pub struct MpRemoteVehicle {
    pub id: u32,
    /// the server's time of the sample
    pub time_ms: u32,
    pub model: u16,
    /// the player whose game simulates it, 0 for nobody's
    pub owner: u16,
    pub state: VehicleState,
}

/// `MpVehicleEvent`'s kinds in mp_core.h
const EVENT_REGISTERED: i32 = 1;
const EVENT_OWNED: i32 = 2;
const EVENT_NOT_OWNED: i32 = 3;
const EVENT_GONE: i32 = 4;
const EVENT_SEAT_REFUSED: i32 = 5;
const EVENT_LOCKED: i32 = 6;
const EVENT_UNLOCKED: i32 = 7;

/// `MpVehicleEvent` in mp_core.h
#[repr(C)]
pub struct MpVehicleEvent {
    pub kind: i32,
    pub vehicle_id: u32,
    /// with EVENT_REGISTERED: the token the vehicle was registered with
    pub token: u32,
}

/// # Safety
/// As `mp_core_client_free`; `state` is null or points to a `VehicleState`.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_register_vehicle(
    client: *mut Client,
    token: u32,
    model: u16,
    state: *const VehicleState,
) {
    if let (Some(client), Some(state)) = (client.as_mut(), state.as_ref()) {
        client.register_vehicle(token, model, *state);
    }
}

/// # Safety
/// As `mp_core_client_register_vehicle`.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_set_vehicle(
    client: *mut Client,
    vehicle_id: u32,
    state: *const VehicleState,
) {
    if let (Some(client), Some(state)) = (client.as_mut(), state.as_ref()) {
        client.set_vehicle(vehicle_id, *state);
    }
}

/// # Safety
/// As `mp_core_client_free`.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_drop_vehicle(client: *mut Client, vehicle_id: u32) {
    if let Some(client) = client.as_mut() {
        client.drop_vehicle(vehicle_id);
    }
}

/// The driver asks for its vehicle's doors to be locked (`locked` not 0), or not.
///
/// # Safety
/// As `mp_core_client_free`.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_lock_vehicle(
    client: *mut Client,
    vehicle_id: u32,
    locked: i32,
) {
    if let Some(client) = client.as_mut() {
        client.lock_vehicle(vehicle_id, locked != 0);
    }
}

/// Writes the next thing the server decided about vehicles to `out` and returns 1, or returns 0 when there is
/// none.
///
/// # Safety
/// As `mp_core_client_free`; `out` is null or points to an `MpVehicleEvent`.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_poll_event(
    client: *mut Client,
    out: *mut MpVehicleEvent,
) -> i32 {
    let (Some(client), false) = (client.as_mut(), out.is_null()) else {
        return 0;
    };
    let Some(event) = client.poll_event() else {
        return 0;
    };
    let (kind, vehicle_id, token) = match event {
        VehicleEvent::Registered { token, vehicle_id } => (EVENT_REGISTERED, vehicle_id, token),
        VehicleEvent::Owner {
            vehicle_id,
            mine: true,
        } => (EVENT_OWNED, vehicle_id, 0),
        VehicleEvent::Owner {
            vehicle_id,
            mine: false,
        } => (EVENT_NOT_OWNED, vehicle_id, 0),
        VehicleEvent::Gone { vehicle_id } => (EVENT_GONE, vehicle_id, 0),
        VehicleEvent::SeatRefused { vehicle_id } => (EVENT_SEAT_REFUSED, vehicle_id, 0),
        VehicleEvent::Locked { vehicle_id, locked } => (
            if locked { EVENT_LOCKED } else { EVENT_UNLOCKED },
            vehicle_id,
            0,
        ),
    };
    out.write(MpVehicleEvent {
        kind,
        vehicle_id,
        token,
    });
    1
}

/// `MpPlayerEvent`'s kinds in mp_core.h
const PLAYER_EVENT_SPAWN: i32 = 1;
const PLAYER_EVENT_HEALTH: i32 = 2;
const PLAYER_EVENT_DEATH: i32 = 3;
const PLAYER_EVENT_STEALTH: i32 = 7;
const PLAYER_EVENT_MOUNT: i32 = 8;
const PLAYER_EVENT_HOLD: i32 = 9;
const PLAYER_EVENT_MARK: i32 = 10;
const PLAYER_EVENT_POPULATION: i32 = 11;
const PLAYER_EVENT_CONTROLS: i32 = 12;
const PLAYER_EVENT_VEHICLE_CRASH: i32 = 13;
const PLAYER_EVENT_ACTOR: i32 = 14;
const PLAYER_EVENT_CAMERA: i32 = 15;
const PLAYER_EVENT_CAMERA_FADE: i32 = 16;
const PLAYER_EVENT_PROJECTILE: i32 = 4;
const PLAYER_EVENT_BLAST: i32 = 5;
const PLAYER_EVENT_VEHICLE_HIT: i32 = 6;

/// `MpPlayerEvent` in mp_core.h
#[repr(C)]
pub struct MpPlayerEvent {
    pub kind: i32,
    /// SPAWN: where, and which way
    pub position: [f32; 3],
    pub heading: f32,
    /// PROJECTILE: how it moves, a second's
    pub velocity: [f32; 3],
    /// SPAWN and HEALTH: the client's player's health. DEATH: 0
    pub health: u8,
    /// HEALTH and DEATH: the weapon that did it. PROJECTILE: the weapon thrown or launched
    pub weapon: u8,
    /// SPAWN: 1 when the server puts the player at position, 0 when it stays where it is
    pub placed: u8,
    /// SPAWN and HEALTH: the client's player's armour
    pub armour: u8,
    /// DEATH: who died. PROJECTILE: whose it is
    pub player_id: u16,
    /// HEALTH and DEATH: who did it, 0 for nobody
    pub by: u16,
    /// SPAWN: the weapons given, and their ammunition
    pub weapon_count: u16,
    pub weapons: [u8; MAX_LOADOUT],
    pub ammunition: [u16; MAX_LOADOUT],
    /// VEHICLE_HIT: the vehicle, what the hit takes from it, and the part hit (position is the place, player_id
    /// whose it is)
    pub vehicle_id: u32,
    pub damage: u16,
    pub part: u8,
    /// MOUNT: the vehicle's model, 0 for none
    pub model: u16,
    /// VEHICLE_CRASH: the vehicle that hit vehicle_id and when on the server's clock; part 0, the first blow:
    /// velocity is the change of its speed, spin of its turn; part 1, how the crash left it: at position, turned
    /// as rotation, moving at velocity and turning at spin
    pub other: u32,
    pub time: u32,
    pub rotation: [f32; 4],
    pub spin: [f32; 3],
}

/// Writes the next thing the server decided about players' lives to `out` and returns 1, or returns 0 when there
/// is none.
///
/// # Safety
/// As `mp_core_client_free`; `out` is null or points to an `MpPlayerEvent`.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_poll_player_event(
    client: *mut Client,
    out: *mut MpPlayerEvent,
) -> i32 {
    let (Some(client), false) = (client.as_mut(), out.is_null()) else {
        return 0;
    };
    let Some(event) = client.poll_player_event() else {
        return 0;
    };
    let mut written = MpPlayerEvent {
        kind: 0,
        placed: 0,
        position: [0.0; 3],
        heading: 0.0,
        velocity: [0.0; 3],
        health: 0,
        armour: 0,
        weapon: 0,
        player_id: 0,
        by: 0,
        weapon_count: 0,
        weapons: [0; MAX_LOADOUT],
        ammunition: [0; MAX_LOADOUT],
        vehicle_id: 0,
        damage: 0,
        part: 0,
        model: 0,
        other: 0,
        time: 0,
        rotation: [0.0; 4],
        spin: [0.0; 3],
    };
    match event {
        PlayerEvent::Spawn {
            placed,
            position,
            heading,
            health,
            armour,
            weapons,
        } => {
            written.kind = PLAYER_EVENT_SPAWN;
            written.armour = armour;
            written.placed = placed as u8;
            written.position = position;
            written.heading = heading;
            written.health = health;
            for (index, (weapon, ammunition)) in weapons.iter().take(MAX_LOADOUT).enumerate() {
                written.weapons[index] = *weapon;
                written.ammunition[index] = *ammunition;
                written.weapon_count = index as u16 + 1;
            }
        }
        PlayerEvent::Projectile {
            player_id,
            weapon,
            position,
            velocity,
        } => {
            written.kind = PLAYER_EVENT_PROJECTILE;
            written.player_id = player_id;
            written.weapon = weapon;
            written.position = position;
            written.velocity = velocity;
        }
        PlayerEvent::VehicleCrash {
            vehicle_id,
            by,
            time,
            part,
            place,
            rotation,
            push,
            spin,
        } => {
            written.kind = PLAYER_EVENT_VEHICLE_CRASH;
            written.time = time;
            written.part = part;
            written.vehicle_id = vehicle_id;
            written.other = by;
            written.position = place;
            written.rotation = rotation;
            written.velocity = push;
            written.spin = spin;
        }
        PlayerEvent::VehicleHit {
            vehicle_id,
            player_id,
            weapon,
            part,
            damage,
            place,
        } => {
            written.kind = PLAYER_EVENT_VEHICLE_HIT;
            written.vehicle_id = vehicle_id;
            written.player_id = player_id;
            written.weapon = weapon;
            written.part = part;
            written.damage = damage;
            written.position = place;
        }
        PlayerEvent::Blast {
            player_id,
            weapon,
            position,
        } => {
            written.kind = PLAYER_EVENT_BLAST;
            written.player_id = player_id;
            written.weapon = weapon;
            written.position = position;
        }
        PlayerEvent::Health {
            health,
            armour,
            by,
            weapon,
            part,
        } => {
            written.kind = PLAYER_EVENT_HEALTH;
            written.part = part;
            written.armour = armour;
            written.health = health;
            written.by = by;
            written.weapon = weapon;
        }
        PlayerEvent::Death {
            player_id,
            killer,
            weapon,
        } => {
            written.kind = PLAYER_EVENT_DEATH;
            written.player_id = player_id;
            written.by = killer;
            written.weapon = weapon;
        }
        PlayerEvent::Mount {
            model,
            position,
            heading,
            colours,
        } => {
            written.kind = PLAYER_EVENT_MOUNT;
            written.model = model;
            written.position = position;
            written.heading = heading;
            written.weapon = colours[0];
            written.part = colours[1];
        }
        PlayerEvent::Hold { on, at } => {
            written.kind = PLAYER_EVENT_HOLD;
            written.placed = on as u8;
            written.vehicle_id = at;
        }
        PlayerEvent::Controls { off } => {
            written.kind = PLAYER_EVENT_CONTROLS;
            written.part = off;
        }
        PlayerEvent::Camera {
            mode,
            position,
            look_at,
            target,
            fov,
            ms,
        } => {
            written.kind = PLAYER_EVENT_CAMERA;
            written.part = mode;
            written.position = position;
            written.velocity = look_at;
            written.player_id = target;
            written.heading = fov;
            written.time = ms as u32;
        }
        PlayerEvent::CameraFade { out, ms, colour } => {
            written.kind = PLAYER_EVENT_CAMERA_FADE;
            written.placed = out as u8;
            written.time = ms as u32;
            written.health = colour[0];
            written.weapon = colour[1];
            written.armour = colour[2];
        }
        PlayerEvent::Actor {
            id,
            model,
            position,
            heading,
            flags,
        } => {
            written.kind = PLAYER_EVENT_ACTOR;
            written.part = id;
            written.model = model;
            written.position = position;
            written.heading = heading;
            written.placed = flags;
        }
        PlayerEvent::Population { peds, vehicles } => {
            written.kind = PLAYER_EVENT_POPULATION;
            written.placed = peds as u8;
            written.part = vehicles as u8;
        }
        PlayerEvent::Mark {
            id,
            kind,
            position,
            toward,
            size,
        } => {
            written.kind = PLAYER_EVENT_MARK;
            written.part = id;
            written.weapon = kind;
            written.position = position;
            written.velocity = toward;
            written.heading = size;
        }
        PlayerEvent::Stealth { killer, victim } => {
            written.kind = PLAYER_EVENT_STEALTH;
            written.player_id = killer;
            written.by = victim;
        }
    }
    out.write(written);
    1
}

/// Tells the server a bullet of the client's player hit the player `target` in its game.
///
/// # Safety
/// As `mp_core_client_free`.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_hit(
    client: *mut Client,
    target: u16,
    weapon: u8,
    part: u8,
) {
    if let Some(client) = client.as_mut() {
        client.hit(target, weapon, part);
    }
}

/// Tells the server a bullet or a blast of the client's player hit a vehicle another game simulates.
///
/// # Safety
/// As `mp_core_client_free`; `place` is null or points to three floats.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_vehicle_hit(
    client: *mut Client,
    vehicle_id: u32,
    weapon: u8,
    part: u8,
    place: *const f32,
) {
    let (Some(client), false) = (client.as_mut(), place.is_null()) else {
        return;
    };
    let place = std::slice::from_raw_parts(place, 3);
    client.vehicle_hit(vehicle_id, weapon, part, [place[0], place[1], place[2]]);
}

/// Tells the server the client's vehicle `by` crashed, in its game, with `vehicle_id` that another game simulates,
/// at `time` on the server's clock: its first blow (`part` 0) changed its speed by `push` and its turn by `spin`;
/// or the crash left it (`part` 1) at `place`, turned as `rotation`, moving at `push` and turning at `spin`.
///
/// # Safety
/// As `mp_core_client_free`; `place`, `push` and `spin` are null or point to three floats each, `rotation` to four.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_vehicle_crash(
    client: *mut Client,
    vehicle_id: u32,
    by: u32,
    time: u32,
    part: u8,
    place: *const f32,
    rotation: *const f32,
    push: *const f32,
    spin: *const f32,
) {
    let Some(client) = client.as_mut() else {
        return;
    };
    if place.is_null() || rotation.is_null() || push.is_null() || spin.is_null() {
        return;
    }
    let place = std::slice::from_raw_parts(place, 3);
    let rotation = std::slice::from_raw_parts(rotation, 4);
    let push = std::slice::from_raw_parts(push, 3);
    let spin = std::slice::from_raw_parts(spin, 3);
    client.vehicle_crash(
        vehicle_id,
        by,
        time,
        part,
        [place[0], place[1], place[2]],
        [rotation[0], rotation[1], rotation[2], rotation[3]],
        [push[0], push[1], push[2]],
        [spin[0], spin[1], spin[2]],
    );
}

/// Tells the server what is hurting the client's player in its own game (fire, gas) is the player `by`'s.
///
/// # Safety
/// As `mp_core_client_free`.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_hurt(client: *mut Client, by: u16, weapon: u8) {
    if let Some(client) = client.as_mut() {
        client.hurt(by, weapon);
    }
}

/// Says a line in the chat (UTF-8, ended by a 0): the server passes it on to everybody, this client included.
///
/// # Safety
/// As `mp_core_client_free`; `text` points to a string ended by a 0.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_chat(client: *mut Client, text: *const c_char) {
    if let (Some(client), false) = (client.as_mut(), text.is_null()) {
        client.chat(&CStr::from_ptr(text).to_string_lossy());
    }
}

/// Says something to the gamemode from one of its display scripts: a name, and `length` bytes of JSON.
///
/// # Safety
/// As `mp_core_client_free`; `name` points to a string ended by a 0, `data` to `length` bytes.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_signal(
    client: *mut Client,
    name: *const c_char,
    data: *const u8,
    length: usize,
) {
    if let (Some(client), false, false) = (client.as_mut(), name.is_null(), data.is_null()) {
        client.signal(
            &CStr::from_ptr(name).to_string_lossy(),
            std::slice::from_raw_parts(data, length),
        );
    }
}

/// The next line of chat: who said it, its name and the line, each UTF-8 ended by a 0 and cut to its buffer's
/// size; 1, or 0 when there is none left.
///
/// # Safety
/// As `mp_core_client_free`; `name` and `text` point to `name_size` and `text_size` bytes.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_poll_chat(
    client: *mut Client,
    player_id: *mut u16,
    name: *mut c_char,
    name_size: usize,
    text: *mut c_char,
    text_size: usize,
) -> i32 {
    let Some(client) = client.as_mut() else {
        return 0;
    };
    let Some((id, line)) = client.poll_chat() else {
        return 0;
    };
    if !player_id.is_null() {
        *player_id = id;
    }
    let said_by = client.name_of(id).unwrap_or("").to_string();
    copy_text(&said_by, name, name_size);
    copy_text(&line, text, text_size);
    1
}

/// The next thing about the gamemode's display scripts, and 1; or 0 when there is none. `kind` is 0 (every script
/// is forgotten), 1 (a script: its name and its text) or 2 (something told to the scripts: its name and what it
/// says, JSON). `data` is given `data_size` bytes at most, a 0 after them; `length` is how many were written.
///
/// # Safety
/// As `mp_core_client_free`; `name` and `data` point to `name_size` and `data_size` bytes, `kind` and `length` to
/// one value each.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_poll_script(
    client: *mut Client,
    kind: *mut i32,
    name: *mut c_char,
    name_size: usize,
    data: *mut c_char,
    data_size: usize,
    length: *mut usize,
) -> i32 {
    let Some(client) = client.as_mut() else {
        return 0;
    };
    if kind.is_null() || data.is_null() || length.is_null() || data_size == 0 {
        return 0;
    }
    let Some((what, called, bytes)) = client.poll_script() else {
        return 0;
    };
    *kind = what as i32;
    copy_text(&called, name, name_size);
    let count = bytes.len().min(data_size - 1);
    std::ptr::copy_nonoverlapping(bytes.as_ptr(), data as *mut u8, count);
    *data.add(count) = 0;
    *length = count;
    1
}

/// The next ghost that came whole, and 1; or 0 when there is none: its number, its model, when its time 0 is on the
/// server's clock, and its frames (24 bytes each: u32 ms, 3 f32 place, 4 i16 rotation by 32767), `data_size` bytes
/// of them at most; `length` is how many bytes were written, 0 when the ghost of that number goes.
///
/// # Safety
/// As `mp_core_client_free`; `data` points to `data_size` bytes, the others to one value each.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_poll_ghost(
    client: *mut Client,
    id: *mut u8,
    model: *mut u16,
    start_at: *mut u32,
    data: *mut u8,
    data_size: usize,
    length: *mut usize,
) -> i32 {
    let Some(client) = client.as_mut() else {
        return 0;
    };
    if id.is_null() || model.is_null() || start_at.is_null() || data.is_null() || length.is_null() {
        return 0;
    }
    let Some((number, what, at, frames)) = client.poll_ghost() else {
        return 0;
    };
    *id = number;
    *model = what;
    *start_at = at;
    let count = frames.len().min(data_size);
    std::ptr::copy_nonoverlapping(frames.as_ptr(), data, count);
    *length = count;
    1
}

/// The next handling the server said, and 1; or 0 when there is none: the model (0: the vehicle this client's
/// player drives) and what differs from the game's own, `capacity` fields at most (`ids[i]` is a field's number in
/// proto.rs's `handling`, `values[i]` its value's 32 bits); `count` is how many were written, 0 for the game's own
/// handling back.
///
/// # Safety
/// As `mp_core_client_free`; `ids` and `values` point to `capacity` values each, the others to one.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_poll_handling(
    client: *mut Client,
    model: *mut u16,
    ids: *mut u8,
    values: *mut u32,
    capacity: usize,
    count: *mut usize,
) -> i32 {
    let Some(client) = client.as_mut() else {
        return 0;
    };
    if model.is_null() || ids.is_null() || values.is_null() || count.is_null() {
        return 0;
    }
    let Some((what, fields)) = client.poll_handling() else {
        return 0;
    };
    *model = what;
    let written = fields.len().min(capacity);
    for (index, (id, bits)) in fields.iter().take(written).enumerate() {
        *ids.add(index) = *id;
        *values.add(index) = *bits;
    }
    *count = written;
    1
}

/// Asks the server for this client's player to look like that (a ped's model).
///
/// # Safety
/// As `mp_core_client_free`.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_set_skin(client: *mut Client, skin: u16) {
    if let Some(client) = client.as_mut() {
        client.set_skin(skin);
    }
}

/// What this client's player looks like, as the server has it.
///
/// # Safety
/// As `mp_core_client_free`.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_own_skin(client: *const Client) -> u16 {
    client.as_ref().map_or(0, |client| client.own_skin())
}

/// What this client's player goes through, as the server says (`proto::collisions`' bits).
///
/// # Safety
/// As `mp_core_client_free`.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_own_collisions(client: *const Client) -> u8 {
    client.as_ref().map_or(0, |client| client.own_collisions())
}

/// The world's clock and weather, when the server has said them since this was last called: 1 and they are
/// written, or 0.
///
/// # Safety
/// As `mp_core_client_free`; the three point to a byte each.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_take_world(
    client: *mut Client,
    hour: *mut u8,
    minute: *mut u8,
    weather: *mut u8,
) -> i32 {
    let Some(client) = client.as_mut() else {
        return 0;
    };
    if hour.is_null() || minute.is_null() || weather.is_null() {
        return 0;
    }
    match client.take_world() {
        Some(world) => {
            *hour = world.0;
            *minute = world.1;
            *weather = world.2;
            1
        }
        None => 0,
    }
}

/// Asks the server for the scores, which `mp_core_client_scores` then gives.
///
/// # Safety
/// As `mp_core_client_free`.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_ask_scores(client: *mut Client) {
    if let Some(client) = client.as_mut() {
        client.ask_scores();
    }
}

/// Writes the scores as the server last sent them, up to `capacity` rows, and how many players are on; returns
/// the rows written.
///
/// # Safety
/// As `mp_core_client_free`; `out` points to `capacity` rows and `total` to a number, or they are null.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_scores(
    client: *const Client,
    out: *mut MpScore,
    capacity: usize,
    total: *mut u16,
) -> usize {
    let Some(client) = client.as_ref() else {
        return 0;
    };
    let (players, rows) = client.scores();
    if !total.is_null() {
        *total = players;
    }
    if out.is_null() {
        return 0;
    }
    let mut written = 0;
    for row in rows.iter().take(capacity) {
        let mut name = [0 as c_char; 64];
        copy_text(
            client.name_of(row.player_id).unwrap_or("?"),
            name.as_mut_ptr(),
            name.len(),
        );
        out.add(written).write(MpScore {
            id: row.player_id,
            kills: row.kills,
            deaths: row.deaths,
            ping_ms: row.ping_ms,
            name,
        });
        written += 1;
    }
    written
}

/// Copies `value` to a C buffer, cut at a character's boundary so that it fits with its ending 0.
unsafe fn copy_text(value: &str, buffer: *mut c_char, size: usize) {
    if buffer.is_null() || size == 0 {
        return;
    }
    let mut end = value.len().min(size - 1);
    while !value.is_char_boundary(end) {
        end -= 1;
    }
    std::ptr::copy_nonoverlapping(value.as_ptr(), buffer as *mut u8, end);
    *buffer.add(end) = 0;
}

/// Tells the server the client's player threw or launched this in its game: where it starts and how it moves (a
/// second's). With the detonator as `weapon`, its charges go off.
///
/// # Safety
/// As `mp_core_client_free`; `position` and `velocity` are null or point to three floats.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_projectile(
    client: *mut Client,
    weapon: u8,
    position: *const f32,
    velocity: *const f32,
) {
    let (Some(client), false, false) = (client.as_mut(), position.is_null(), velocity.is_null())
    else {
        return;
    };
    let position = std::slice::from_raw_parts(position, 3);
    let velocity = std::slice::from_raw_parts(velocity, 3);
    client.projectile(
        weapon,
        [position[0], position[1], position[2]],
        [velocity[0], velocity[1], velocity[2]],
    );
}

/// What the client's player threw went off at `position`, in its game.
///
/// # Safety
/// As `mp_core_client_free`; `position` is null or points to three floats.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_blast(
    client: *mut Client,
    weapon: u8,
    position: *const f32,
) {
    let (Some(client), false) = (client.as_mut(), position.is_null()) else {
        return;
    };
    let position = std::slice::from_raw_parts(position, 3);
    client.blast(weapon, [position[0], position[1], position[2]]);
}

/// Copies up to `capacity` of the vehicles other games simulate into `out` and returns how many there are in
/// all.
///
/// # Safety
/// As `mp_core_client_free`; `out` is null or points to `capacity` `MpRemoteVehicle`s.
#[no_mangle]
pub unsafe extern "C" fn mp_core_client_vehicles(
    client: *const Client,
    out: *mut MpRemoteVehicle,
    capacity: usize,
) -> usize {
    let Some(client) = client.as_ref() else {
        return 0;
    };
    if !out.is_null() {
        for (index, vehicle) in client.vehicles().take(capacity).enumerate() {
            let RemoteVehicle {
                id,
                model,
                owner,
                state,
                time_ms,
            } = *vehicle;
            out.add(index).write(MpRemoteVehicle {
                id,
                time_ms,
                model,
                owner,
                state,
            });
        }
    }
    client.vehicle_count()
}
