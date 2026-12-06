//! The protocol's constants and messages. These types are the protocol: the server and the game both use this file,
//! so there is nothing to keep in step (mp/docs/architecture.md, decision 7).

use crate::wire::{Reader, WireError, WireResult, Writer};

/// Checked in the handshake: a client built from another version of this file is refused.
pub const PROTOCOL_VERSION: u32 = 1;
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

/// Where a player is and how it moves. Phase 2's first form: on foot only, plain floats. The fields the game needs
/// to animate a puppet, and their packing to the bits they need, come next.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct PlayerState {
    pub position: [f32; 3],
    pub velocity: [f32; 3],
    pub heading: f32,
    pub flags: u16,
}

impl PlayerState {
    pub const WIRE_LENGTH: usize = 30;

    pub fn write(&self, writer: &mut Writer) {
        for value in self.position.iter().chain(self.velocity.iter()) {
            writer.f32(*value);
        }
        writer.f32(self.heading);
        writer.u16(self.flags);
    }

    pub fn read(reader: &mut Reader) -> WireResult<Self> {
        let mut state = PlayerState::default();
        for value in state.position.iter_mut().chain(state.velocity.iter_mut()) {
            *value = reader.f32()?;
        }
        state.heading = reader.f32()?;
        state.flags = reader.u16()?;
        Ok(state)
    }

    pub fn is_finite(&self) -> bool {
        self.position.iter().chain(self.velocity.iter()).all(|value| value.is_finite()) && self.heading.is_finite()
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
    pub const WIRE_LENGTH: usize = 2 + 4 + PlayerState::WIRE_LENGTH;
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
            Message::Welcome { player_id, tick_rate } => {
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
            TYPE_WELCOME => Message::Welcome { player_id: reader.u16()?, tick_rate: reader.u8()? },
            TYPE_JOINED => Message::Joined { player_id: reader.u16()?, name: reader.short_string()? },
            TYPE_LEFT => Message::Left { player_id: reader.u16()? },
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
    let cleaned: String = name.chars().filter(|character| !character.is_control()).take(MAX_NAME_CHARS).collect();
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
        assert_eq!(Message::decode_body(message.message_type(), &body), Ok(Some(message)));
    }

    #[test]
    fn every_message_round_trips() {
        let state = PlayerState { position: [1.0, -2.0, 3.5], velocity: [0.1, 0.2, 0.3], heading: 1.5, flags: 9 };
        round_trip(Message::State(state));
        round_trip(Message::Snapshot(vec![
            SnapshotEntry { player_id: 3, time_ms: 1234, state },
            SnapshotEntry { player_id: 900, time_ms: 99, state: PlayerState::default() },
        ]));
        round_trip(Message::Welcome { player_id: 7, tick_rate: 30 });
        round_trip(Message::Joined { player_id: 7, name: "Sweet".into() });
        round_trip(Message::Left { player_id: 7 });
    }

    #[test]
    fn lengths_are_what_the_constants_say() {
        let state = Message::State(PlayerState::default());
        assert_eq!(state.encode_body().len(), PlayerState::WIRE_LENGTH);
        let entry = SnapshotEntry { player_id: 1, time_ms: 1, state: PlayerState::default() };
        assert_eq!(Message::Snapshot(vec![entry]).encode_body().len(), 1 + SnapshotEntry::WIRE_LENGTH);
    }

    #[test]
    fn bad_bodies_are_errors_and_unknown_types_are_skipped() {
        assert_eq!(Message::decode_body(TYPE_STATE, &[0; 5]), Err(WireError::Truncated));
        assert_eq!(Message::decode_body(TYPE_LEFT, &[0; 3]), Err(WireError::Invalid));
        assert_eq!(Message::decode_body(TYPE_SNAPSHOT, &[200]), Err(WireError::Truncated));
        assert_eq!(Message::decode_body(200, &[1, 2, 3]), Ok(None));
    }

    #[test]
    fn names_are_cleaned() {
        assert_eq!(clean_name("  CJ\n"), "CJ");
        assert_eq!(clean_name("\u{7}\u{0}"), "Player");
        assert_eq!(clean_name(&"x".repeat(100)).chars().count(), MAX_NAME_CHARS);
    }
}
