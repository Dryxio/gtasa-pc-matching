//! The protocol's constants and messages. These types are the protocol: the server and the game both use this file,
//! so there is nothing to keep in step (mp/docs/architecture.md, decision 7).

use crate::wire::{Reader, WireError, WireResult, Writer};

/// Checked in the handshake: a client built from another version of this file is refused.
pub const PROTOCOL_VERSION: u32 = 2;
/// The largest datagram either side sends, which fits any path's MTU.
pub const MAX_DATAGRAM: usize = 1200;
/// Server ticks, and the most a client sends its own state, a second.
pub const TICK_RATE: u32 = 30;
/// A connection that hears nothing for this long is closed.
pub const TIMEOUT_MS: u64 = 10_000;
pub const MAX_NAME_CHARS: usize = 24;

/// The first byte of every datagram.
pub mod packet {
    pub const HELLO: u8 = 1;
    pub const COOKIE: u8 = 2;
    pub const CONNECT: u8 = 3;
    pub const ACCEPT: u8 = 4;
    pub const DATA: u8 = 5;
    pub const REJECT: u8 = 6;
}

/// Why the server refuses a connection.
pub mod reject {
    pub const VERSION: u8 = 1;
    pub const FULL: u8 = 2;
}

/// `PlayerState::flags`: what the player is doing, as its own game has it (a state, not a key press, so a lost
/// datagram loses nothing).
pub mod state_flags {
    pub const SPRINT: u16 = 1 << 0;
    pub const DUCK: u16 = 1 << 1;
    pub const JUMP: u16 = 1 << 2;
    /// driving a vehicle: the state's vehicle fields hold it, and position and velocity are the vehicle's
    pub const VEHICLE: u16 = 1 << 3;
    pub const HANDBRAKE: u16 = 1 << 4;
    /// every bit that means something: a sample with another set is refused
    pub const ALL: u16 = SPRINT | DUCK | JUMP | VEHICLE | HANDBRAKE;
}

/// `PlayerState::move_amount` at a stick pushed all the way.
pub const MOVE_AMOUNT_FULL: u16 = 128;

/// Where a player is, how it moves and what it's asking its character to do. On foot only, plain floats; packing
/// to the bits each field needs comes later.
///
/// `position`, `velocity` and `heading` are where the player's own game has it: what the others correct to.
/// `move_heading`, `move_amount` and `flags` are its commands, which the others' games play on a player of their
/// own so that it's animated as the game animates a player. They change what a player looks like to the others,
/// never where it is.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct PlayerState {
    pub position: [f32; 3],
    pub velocity: [f32; 3],
    pub heading: f32,
    /// the heading the player is steering towards, in the world
    pub move_heading: f32,
    pub flags: u16,
    /// how far the stick is pushed, 0 to `MOVE_AMOUNT_FULL`
    pub move_amount: u16,
    // The vehicle the player drives, when `flags` has VEHICLE; not on the wire otherwise. For now a vehicle is
    // its driver's: vehicles as things of their own, with an owner, come with the world's (architecture.md, 2).
    /// the vehicle's orientation, a unit quaternion (x, y, z, w)
    pub rotation: [f32; 4],
    /// radians a second about the world's axes
    pub turn_speed: [f32; 3],
    /// the game's model number
    pub vehicle_model: u16,
    /// the driver's commands: steering -128 (left) to 127, the two pedals 0 to 255
    pub steer: i8,
    pub gas: u8,
    pub brake: u8,
}

/// The game's vehicle models.
pub const VEHICLE_MODELS: std::ops::RangeInclusive<u16> = 400..=611;

impl PlayerState {
    /// on foot
    pub const WIRE_LENGTH: usize = 36;
    /// what driving a vehicle adds
    pub const VEHICLE_WIRE_LENGTH: usize = 16 + 12 + 2 + 3;

    pub fn wire_length(&self) -> usize {
        if self.flags & state_flags::VEHICLE != 0 {
            Self::WIRE_LENGTH + Self::VEHICLE_WIRE_LENGTH
        } else {
            Self::WIRE_LENGTH
        }
    }

    pub fn write(&self, writer: &mut Writer) {
        for value in self.position.iter().chain(self.velocity.iter()) {
            writer.f32(*value);
        }
        writer.f32(self.heading);
        writer.f32(self.move_heading);
        writer.u16(self.flags);
        writer.u16(self.move_amount);
        if self.flags & state_flags::VEHICLE != 0 {
            for value in self.rotation.iter().chain(self.turn_speed.iter()) {
                writer.f32(*value);
            }
            writer.u16(self.vehicle_model);
            writer.u8(self.steer as u8);
            writer.u8(self.gas);
            writer.u8(self.brake);
        }
    }

    pub fn read(reader: &mut Reader) -> WireResult<Self> {
        let mut state = PlayerState::default();
        for value in state.position.iter_mut().chain(state.velocity.iter_mut()) {
            *value = reader.f32()?;
        }
        state.heading = reader.f32()?;
        state.move_heading = reader.f32()?;
        state.flags = reader.u16()?;
        state.move_amount = reader.u16()?;
        if state.flags & state_flags::VEHICLE != 0 {
            for value in state.rotation.iter_mut().chain(state.turn_speed.iter_mut()) {
                *value = reader.f32()?;
            }
            state.vehicle_model = reader.u16()?;
            state.steer = reader.u8()? as i8;
            state.gas = reader.u8()?;
            state.brake = reader.u8()?;
        }
        Ok(state)
    }

    pub fn is_finite(&self) -> bool {
        self.position
            .iter()
            .chain(self.velocity.iter())
            .all(|value| value.is_finite())
            && self.heading.is_finite()
            && self.move_heading.is_finite()
            && self
                .rotation
                .iter()
                .chain(self.turn_speed.iter())
                .all(|value| value.is_finite())
    }

    /// Whether the commands are ones a game can send: no unknown flag, a stick no further than all the way.
    pub fn commands_are_valid(&self) -> bool {
        self.flags & !state_flags::ALL == 0 && self.move_amount <= MOVE_AMOUNT_FULL
    }

    /// Whether the vehicle fields are ones a game can send: a vehicle's model, an orientation that is one.
    pub fn vehicle_is_valid(&self) -> bool {
        if self.flags & state_flags::VEHICLE == 0 {
            return true;
        }
        let length: f32 = self.rotation.iter().map(|value| value * value).sum();
        VEHICLE_MODELS.contains(&self.vehicle_model) && (0.9..=1.1).contains(&length)
    }
}

/// One player in a snapshot: who, the server's time when it received the sample, and the sample.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct SnapshotEntry {
    pub player_id: u16,
    pub time_ms: u32,
    pub state: PlayerState,
}

impl SnapshotEntry {
    /// with a player on foot: the shortest
    pub const WIRE_LENGTH: usize = 2 + 4 + PlayerState::WIRE_LENGTH;

    pub fn wire_length(&self) -> usize {
        2 + 4 + self.state.wire_length()
    }
}

/// Everything that travels inside an encrypted datagram. On the wire a message is its type, its length and its
/// body; a reliable one has its number before the body.
#[derive(Clone, Debug, PartialEq)]
pub enum Message {
    // the Stream lane: newest wins, never sent again
    /// client to server: the client's own player
    State(PlayerState),
    /// server to client: the players the server chose to send this tick
    Snapshot(Vec<SnapshotEntry>),

    // the Event lane: arrives, in order
    /// server to client, first: who the client is
    Welcome { player_id: u16, tick_rate: u8 },
    /// server to client: a player is on the server
    Joined { player_id: u16, name: String },
    /// server to client: a player has gone
    Left { player_id: u16 },
}

const TYPE_STATE: u8 = 1;
const TYPE_SNAPSHOT: u8 = 2;
/// types from here up are reliable
const FIRST_RELIABLE_TYPE: u8 = 16;
const TYPE_WELCOME: u8 = 16;
const TYPE_JOINED: u8 = 17;
const TYPE_LEFT: u8 = 18;

/// type and length
pub const MESSAGE_HEADER_LENGTH: usize = 3;
pub const SNAPSHOT_HEADER_LENGTH: usize = MESSAGE_HEADER_LENGTH + 1;
pub const MAX_SNAPSHOT_ENTRIES: usize = 255;

pub fn is_reliable_type(message_type: u8) -> bool {
    message_type >= FIRST_RELIABLE_TYPE
}

impl Message {
    pub fn message_type(&self) -> u8 {
        match self {
            Message::State(_) => TYPE_STATE,
            Message::Snapshot(_) => TYPE_SNAPSHOT,
            Message::Welcome { .. } => TYPE_WELCOME,
            Message::Joined { .. } => TYPE_JOINED,
            Message::Left { .. } => TYPE_LEFT,
        }
    }

    pub fn is_reliable(&self) -> bool {
        is_reliable_type(self.message_type())
    }

    /// the body alone, with no type, length or number
    pub fn encode_body(&self) -> Vec<u8> {
        let mut writer = Writer::new();
        match self {
            Message::State(state) => state.write(&mut writer),
            Message::Snapshot(entries) => {
                let count = entries.len().min(MAX_SNAPSHOT_ENTRIES);
                writer.u8(count as u8);
                for entry in &entries[..count] {
                    writer.u16(entry.player_id);
                    writer.u32(entry.time_ms);
                    entry.state.write(&mut writer);
                }
            }
            Message::Welcome {
                player_id,
                tick_rate,
            } => {
                writer.u16(*player_id);
                writer.u8(*tick_rate);
            }
            Message::Joined { player_id, name } => {
                writer.u16(*player_id);
                writer.short_string(name);
            }
            Message::Left { player_id } => writer.u16(*player_id),
        }
        writer.into_vec()
    }

    /// `Ok(None)` for a type this version doesn't know, which is skipped
    pub fn decode_body(message_type: u8, body: &[u8]) -> WireResult<Option<Message>> {
        let mut reader = Reader::new(body);
        let message = match message_type {
            TYPE_STATE => Message::State(PlayerState::read(&mut reader)?),
            TYPE_SNAPSHOT => {
                let count = reader.u8()? as usize;
                let mut entries = Vec::with_capacity(count);
                for _ in 0..count {
                    entries.push(SnapshotEntry {
                        player_id: reader.u16()?,
                        time_ms: reader.u32()?,
                        state: PlayerState::read(&mut reader)?,
                    });
                }
                Message::Snapshot(entries)
            }
            TYPE_WELCOME => Message::Welcome {
                player_id: reader.u16()?,
                tick_rate: reader.u8()?,
            },
            TYPE_JOINED => Message::Joined {
                player_id: reader.u16()?,
                name: reader.short_string()?,
            },
            TYPE_LEFT => Message::Left {
                player_id: reader.u16()?,
            },
            _ => return Ok(None),
        };
        if !reader.is_empty() {
            return Err(WireError::Invalid);
        }
        Ok(Some(message))
    }
}

/// A name as the server keeps it: no control characters, at most `MAX_NAME_CHARS`, never empty.
pub fn clean_name(name: &str) -> String {
    let cleaned: String = name
        .chars()
        .filter(|character| !character.is_control())
        .take(MAX_NAME_CHARS)
        .collect();
    let trimmed = cleaned.trim();
    if trimmed.is_empty() {
        "Player".to_string()
    } else {
        trimmed.to_string()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn round_trip(message: Message) {
        let body = message.encode_body();
        assert_eq!(
            Message::decode_body(message.message_type(), &body),
            Ok(Some(message))
        );
    }

    #[test]
    fn every_message_round_trips() {
        let state = PlayerState {
            position: [1.0, -2.0, 3.5],
            velocity: [0.1, 0.2, 0.3],
            heading: 1.5,
            move_heading: -0.5,
            flags: 5,
            move_amount: 128,
            ..Default::default()
        };
        let driving = PlayerState {
            flags: state_flags::VEHICLE | state_flags::HANDBRAKE,
            rotation: [0.0, 0.0, 0.6, 0.8],
            turn_speed: [0.0, 0.0, 1.5],
            vehicle_model: 411,
            steer: -128,
            gas: 255,
            brake: 3,
            ..state
        };
        round_trip(Message::State(driving));
        assert_eq!(
            Message::State(driving).encode_body().len(),
            driving.wire_length()
        );
        round_trip(Message::State(state));
        round_trip(Message::Snapshot(vec![
            SnapshotEntry {
                player_id: 3,
                time_ms: 1234,
                state,
            },
            SnapshotEntry {
                player_id: 900,
                time_ms: 99,
                state: PlayerState::default(),
            },
        ]));
        round_trip(Message::Welcome {
            player_id: 7,
            tick_rate: 30,
        });
        round_trip(Message::Joined {
            player_id: 7,
            name: "Sweet".into(),
        });
        round_trip(Message::Left { player_id: 7 });
    }

    #[test]
    fn lengths_are_what_the_constants_say() {
        let state = Message::State(PlayerState::default());
        assert_eq!(state.encode_body().len(), PlayerState::WIRE_LENGTH);
        let entry = SnapshotEntry {
            player_id: 1,
            time_ms: 1,
            state: PlayerState::default(),
        };
        assert_eq!(
            Message::Snapshot(vec![entry]).encode_body().len(),
            1 + SnapshotEntry::WIRE_LENGTH
        );
    }

    #[test]
    fn bad_bodies_are_errors_and_unknown_types_are_skipped() {
        assert_eq!(
            Message::decode_body(TYPE_STATE, &[0; 5]),
            Err(WireError::Truncated)
        );
        assert_eq!(
            Message::decode_body(TYPE_LEFT, &[0; 3]),
            Err(WireError::Invalid)
        );
        assert_eq!(
            Message::decode_body(TYPE_SNAPSHOT, &[200]),
            Err(WireError::Truncated)
        );
        assert_eq!(Message::decode_body(200, &[1, 2, 3]), Ok(None));
    }

    #[test]
    fn names_are_cleaned() {
        assert_eq!(clean_name("  CJ\n"), "CJ");
        assert_eq!(clean_name("\u{7}\u{0}"), "Player");
        assert_eq!(clean_name(&"x".repeat(100)).chars().count(), MAX_NAME_CHARS);
    }
}
