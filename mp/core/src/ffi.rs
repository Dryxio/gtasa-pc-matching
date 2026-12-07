//! The C interface the game's client module calls (`mp/core/include/mp_core.h` declares the same). Every function
//! takes a null handle without harm, and none blocks.

use std::ffi::{c_char, CStr};

use crate::client::{Client, RemoteVehicle, Status, VehicleEvent};
use crate::proto::{PlayerState, VehicleState};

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
    };
    out.write(MpVehicleEvent {
        kind,
        vehicle_id,
        token,
    });
    1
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
