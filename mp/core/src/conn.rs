//! An established connection, the same on both sides: numbered and encrypted datagrams, refusal of replays, the
//! reliable lane, and the round trip and clock measurements.
//!
//! A data datagram is `[DATA][connection id u32][sequence u64]` in clear (and authenticated), then the encrypted
//! part: the highest reliable message received in order, this side's clock, the other side's clock echoed with how
//! long it was held, then messages.

use std::collections::{BTreeMap, VecDeque};
use std::time::{Duration, Instant};

use crate::crypto::{Cipher, Direction, SessionKeys, TAG_LENGTH};
use crate::proto::{is_reliable_type, packet, Message, MAX_DATAGRAM, MESSAGE_HEADER_LENGTH};
use crate::wire::{Reader, WireError, Writer};

/// type, connection id, sequence
pub const DATA_HEADER_LENGTH: usize = 1 + 4 + 8;
/// ack, clock, echoed clock, hold
const INNER_HEADER_LENGTH: usize = 4 + 4 + 4 + 2;
/// the most message bytes one datagram carries
pub const MAX_PAYLOAD: usize = MAX_DATAGRAM - DATA_HEADER_LENGTH - TAG_LENGTH - INNER_HEADER_LENGTH;
/// reliable messages received ahead of a missing one that are kept; one further ahead is dropped and sent again
const MAX_EARLY: u32 = 1024;
/// reliable messages waiting for their acknowledgement beyond which the connection is considered broken
pub const MAX_UNACKED: usize = 4096;
const MIN_RESEND: Duration = Duration::from_millis(100);

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum OpenError {
    /// not a data datagram of this connection
    NotOurs,
    /// its number was seen before, or is too old
    Replayed,
    /// not made with this connection's key, or changed on the way
    Forged,
    /// authentic, but its contents don't parse: the other side is broken or hostile
    Malformed(WireError),
}

/// Remembers which of the last 64 datagram numbers were received.
#[derive(Default)]
struct ReplayWindow {
    highest: u64,
    seen: u64,
}

impl ReplayWindow {
    fn is_new(&self, sequence: u64) -> bool {
        if sequence > self.highest {
            return true;
        }
        let age = self.highest - sequence;
        age < 64 && self.seen & (1 << age) == 0
    }

    fn record(&mut self, sequence: u64) {
        if sequence > self.highest {
            let shift = sequence - self.highest;
            self.seen = if shift >= 64 { 0 } else { self.seen << shift };
            self.seen |= 1;
            self.highest = sequence;
        } else {
            self.seen |= 1 << (self.highest - sequence);
        }
    }
}

struct Pending {
    id: u32,
    message_type: u8,
    body: Vec<u8>,
    last_sent: Option<Instant>,
}

pub struct Connection {
    pub id: u32,
    cipher: Cipher,
    send_sequence: u64,
    replay: ReplayWindow,

    next_reliable_id: u32,
    unacked: VecDeque<Pending>,
    delivered: u32,
    early: BTreeMap<u32, (u8, Vec<u8>)>,

    /// the other side's clock in its last datagram, and when it came
    their_clock: Option<(u32, Instant)>,
    pub round_trip_ms: Option<f32>,
    /// the other side's clock minus this side's
    pub clock_offset_ms: Option<f64>,
    pub last_received: Instant,
}

/// The connection id and sequence of a data datagram, with nothing checked.
pub fn peek_data_header(datagram: &[u8]) -> Option<(u32, u64)> {
    if datagram.len() < DATA_HEADER_LENGTH + TAG_LENGTH || datagram[0] != packet::DATA {
        return None;
    }
    let id = u32::from_le_bytes(datagram[1..5].try_into().ok()?);
    let sequence = u64::from_le_bytes(datagram[5..13].try_into().ok()?);
    Some((id, sequence))
}

impl Connection {
    /// `sending` is the direction this side sends in. Sequence 0 belongs to the handshake.
    pub fn new(id: u32, keys: &SessionKeys, sending: Direction, now: Instant) -> Self {
        Self {
            id,
            cipher: Cipher::new(keys, sending),
            send_sequence: 1,
            replay: ReplayWindow {
                highest: 0,
                seen: 1,
            },
            next_reliable_id: 1,
            unacked: VecDeque::new(),
            delivered: 0,
            early: BTreeMap::new(),
            their_clock: None,
            round_trip_ms: None,
            clock_offset_ms: None,
            last_received: now,
        }
    }

    /// When the other side sent its last datagram, on this side's clock (`clock_ms` is now): what it stamped, less
    /// the difference between the two clocks. Never later than now, nor more than `oldest_ms` before it: the stamp
    /// is the other side's word. Now, until the difference between the clocks is known.
    pub fn sent_at(&self, clock_ms: u32, oldest_ms: u32) -> u32 {
        let (Some((their_clock, _)), Some(offset)) = (self.their_clock, self.clock_offset_ms)
        else {
            return clock_ms;
        };
        let age = clock_ms as f64 + offset - their_clock as f64;
        // the clocks wrap: the age is the short way round
        let age = (age + 2147483648.0).rem_euclid(4294967296.0) - 2147483648.0;
        clock_ms.wrapping_sub(age.clamp(0.0, oldest_ms as f64) as u32)
    }

    /// Puts a message on the reliable lane: it's sent with the next datagram, and again until acknowledged.
    pub fn queue_reliable(&mut self, message: &Message) {
        debug_assert!(message.is_reliable());
        self.unacked.push_back(Pending {
            id: self.next_reliable_id,
            message_type: message.message_type(),
            body: message.encode_body(),
            last_sent: None,
        });
        self.next_reliable_id = self.next_reliable_id.wrapping_add(1);
    }

    pub fn unacked_count(&self) -> usize {
        self.unacked.len()
    }

    /// Whether a reliable message hasn't been sent once yet: a sender with many (a gamemode's screens and images
    /// for a player that joins) sends more than one datagram a tick.
    pub fn has_unsent(&self) -> bool {
        self.unacked
            .back()
            .is_some_and(|pending| pending.last_sent.is_none())
    }

    fn resend_after(&self) -> Duration {
        match self.round_trip_ms {
            Some(round_trip) => MIN_RESEND.max(Duration::from_secs_f32(round_trip * 1.5 / 1000.0)),
            None => MIN_RESEND * 2,
        }
    }

    /// Builds the next datagram: the reliable messages that are due, then what `unreliable` gives for the bytes
    /// left (it's told how many). `clock_ms` is this side's clock, never 0.
    pub fn build_datagram(
        &mut self,
        now: Instant,
        clock_ms: u32,
        unreliable: impl FnOnce(usize) -> Vec<Message>,
    ) -> Vec<u8> {
        let mut plain = Writer::new();
        plain.u32(self.delivered);
        plain.u32(clock_ms.max(1));
        match self.their_clock {
            Some((clock, when)) => {
                plain.u32(clock);
                plain.u16(now.duration_since(when).as_millis().min(u16::MAX as u128) as u16);
            }
            None => {
                plain.u32(0);
                plain.u16(0);
            }
        }

        let mut space = MAX_PAYLOAD;
        let resend_after = self.resend_after();
        for pending in self.unacked.iter_mut() {
            let length = MESSAGE_HEADER_LENGTH + 4 + pending.body.len();
            if length > space {
                break;
            }
            let due = pending
                .last_sent
                .map_or(true, |sent| now.duration_since(sent) >= resend_after);
            if !due {
                continue;
            }
            plain.u8(pending.message_type);
            plain.u16((4 + pending.body.len()) as u16);
            plain.u32(pending.id);
            plain.bytes(&pending.body);
            pending.last_sent = Some(now);
            space -= length;
        }

        for message in unreliable(space) {
            debug_assert!(!message.is_reliable());
            let body = message.encode_body();
            let length = MESSAGE_HEADER_LENGTH + body.len();
            if length > space {
                continue;
            }
            plain.u8(message.message_type());
            plain.u16(body.len() as u16);
            plain.bytes(&body);
            space -= length;
        }

        let sequence = self.send_sequence;
        self.send_sequence += 1;
        let mut datagram = Writer::new();
        datagram.u8(packet::DATA);
        datagram.u32(self.id);
        datagram.u64(sequence);
        let sealed = self
            .cipher
            .seal(sequence, datagram.as_slice(), plain.as_slice());
        datagram.bytes(&sealed);
        datagram.into_vec()
    }

    /// Checks and opens a datagram, and returns its messages: every unreliable one, and the reliable ones that are
    /// now in order. Nothing of the connection changes unless the datagram is authentic and new.
    pub fn open_datagram(
        &mut self,
        now: Instant,
        clock_ms: u32,
        datagram: &[u8],
    ) -> Result<Vec<Message>, OpenError> {
        let (id, sequence) = peek_data_header(datagram).ok_or(OpenError::NotOurs)?;
        if id != self.id {
            return Err(OpenError::NotOurs);
        }
        if !self.replay.is_new(sequence) {
            return Err(OpenError::Replayed);
        }
        let (header, sealed) = datagram.split_at(DATA_HEADER_LENGTH);
        let plain = self
            .cipher
            .open(sequence, header, sealed)
            .ok_or(OpenError::Forged)?;
        self.replay.record(sequence);
        self.last_received = now;

        let mut reader = Reader::new(&plain);
        self.read_inner_header(&mut reader, now, clock_ms)
            .map_err(OpenError::Malformed)?;
        self.read_messages(&mut reader)
            .map_err(OpenError::Malformed)
    }

    fn read_inner_header(
        &mut self,
        reader: &mut Reader,
        now: Instant,
        clock_ms: u32,
    ) -> Result<(), WireError> {
        let acknowledged = reader.u32()?;
        let their_clock = reader.u32()?;
        let echoed = reader.u32()?;
        let held_ms = reader.u16()?;

        while self
            .unacked
            .front()
            .map_or(false, |pending| at_or_before(pending.id, acknowledged))
        {
            self.unacked.pop_front();
        }
        self.their_clock = Some((their_clock, now));
        if echoed != 0 {
            let round_trip = clock_ms.wrapping_sub(echoed) as i32 as f32 - held_ms as f32;
            if (0.0..60_000.0).contains(&round_trip) {
                let smoothed = match self.round_trip_ms {
                    Some(previous) => previous * 0.875 + round_trip * 0.125,
                    None => round_trip,
                };
                self.round_trip_ms = Some(smoothed);
                // their clock now is what they stamped plus half the trip back to us
                let offset = their_clock as f64 + round_trip as f64 / 2.0 - clock_ms as f64;
                self.clock_offset_ms = Some(match self.clock_offset_ms {
                    Some(previous) if (previous - offset).abs() < 1000.0 => {
                        previous * 0.9 + offset * 0.1
                    }
                    _ => offset,
                });
            }
        }
        Ok(())
    }

    fn read_messages(&mut self, reader: &mut Reader) -> Result<Vec<Message>, WireError> {
        let mut messages = Vec::new();
        while !reader.is_empty() {
            let message_type = reader.u8()?;
            let length = reader.u16()? as usize;
            let mut body = Reader::new(reader.bytes(length)?);
            if !is_reliable_type(message_type) {
                if let Some(message) = Message::decode_body(message_type, body.rest())? {
                    messages.push(message);
                }
                continue;
            }
            let id = body.u32()?;
            let ahead = id.wrapping_sub(self.delivered);
            if ahead == 0 || ahead > MAX_EARLY {
                continue; // received before, or too far ahead to keep
            }
            self.early
                .entry(id)
                .or_insert_with(|| (message_type, body.rest().to_vec()));
            while let Some((early_type, early_body)) =
                self.early.remove(&self.delivered.wrapping_add(1))
            {
                self.delivered = self.delivered.wrapping_add(1);
                if let Some(message) = Message::decode_body(early_type, &early_body)? {
                    messages.push(message);
                }
            }
        }
        Ok(messages)
    }
}

/// `id` is `reference` or before it, on numbers that wrap
fn at_or_before(id: u32, reference: u32) -> bool {
    reference.wrapping_sub(id) < u32::MAX / 2
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::crypto::{derive_session_keys, KeyPair};
    use crate::proto::PlayerState;

    fn pair() -> (Connection, Connection, Instant) {
        let client = KeyPair::generate();
        let server = KeyPair::generate();
        let keys =
            derive_session_keys(&client, &server.public, &client.public, &server.public).unwrap();
        let now = Instant::now();
        (
            Connection::new(5, &keys, Direction::ClientToServer, now),
            Connection::new(5, &keys, Direction::ServerToClient, now),
            now,
        )
    }

    fn state(x: f32) -> Message {
        Message::State(PlayerState {
            position: [x, 0.0, 0.0],
            ..Default::default()
        })
    }

    #[test]
    fn replay_window() {
        let mut window = ReplayWindow {
            highest: 0,
            seen: 1,
        };
        assert!(!window.is_new(0));
        for sequence in [1, 2, 5] {
            assert!(window.is_new(sequence));
            window.record(sequence);
        }
        assert!(!window.is_new(5) && !window.is_new(2));
        assert!(window.is_new(4) && window.is_new(3));
        window.record(200);
        assert!(!window.is_new(100), "older than the window");
        assert!(window.is_new(199));
    }

    #[test]
    fn a_datagram_is_delivered_once() {
        let (mut client, mut server, now) = pair();
        let datagram = client.build_datagram(now, 10, |_| vec![state(1.0)]);
        assert!(datagram.len() <= MAX_DATAGRAM);
        assert_eq!(
            server.open_datagram(now, 10, &datagram),
            Ok(vec![state(1.0)])
        );
        assert_eq!(
            server.open_datagram(now, 10, &datagram),
            Err(OpenError::Replayed)
        );
    }

    #[test]
    fn forged_and_foreign_datagrams_change_nothing() {
        let (mut client, mut server, now) = pair();
        let mut datagram = client.build_datagram(now, 10, |_| vec![state(1.0)]);
        let last = datagram.len() - 1;
        datagram[last] ^= 1;
        assert_eq!(
            server.open_datagram(now, 10, &datagram),
            Err(OpenError::Forged)
        );
        datagram[last] ^= 1;
        let mut other_id = datagram.clone();
        other_id[1] ^= 1;
        assert_eq!(
            server.open_datagram(now, 10, &other_id),
            Err(OpenError::NotOurs)
        );
        assert_eq!(
            server.open_datagram(now, 10, &[packet::DATA, 1, 2]),
            Err(OpenError::NotOurs)
        );
        // the forgery didn't use up the number
        assert_eq!(
            server.open_datagram(now, 10, &datagram),
            Ok(vec![state(1.0)])
        );
    }

    #[test]
    fn reliable_messages_survive_loss_and_arrive_in_order() {
        let (mut client, mut server, start) = pair();
        for player_id in 1..=3 {
            server.queue_reliable(&Message::Left { player_id });
        }
        // the first datagram is lost
        let lost = server.build_datagram(start, 1, |_| vec![]);
        assert!(lost.len() > DATA_HEADER_LENGTH + TAG_LENGTH + INNER_HEADER_LENGTH);
        // too soon to send them again
        let soon = start + Duration::from_millis(10);
        let empty = server.build_datagram(soon, 11, |_| vec![]);
        assert_eq!(client.open_datagram(soon, 11, &empty), Ok(vec![]));
        // then they are sent again
        let later = start + Duration::from_millis(500);
        let resent = server.build_datagram(later, 501, |_| vec![]);
        let expected: Vec<Message> = (1..=3)
            .map(|player_id| Message::Left { player_id })
            .collect();
        assert_eq!(client.open_datagram(later, 501, &resent), Ok(expected));
        // the client's acknowledgement empties the server's queue
        let reply = client.build_datagram(later, 501, |_| vec![]);
        assert_eq!(server.unacked_count(), 3);
        server.open_datagram(later, 502, &reply).unwrap();
        assert_eq!(server.unacked_count(), 0);
    }

    #[test]
    fn an_early_reliable_message_waits_for_the_missing_one() {
        let (mut client, mut server, now) = pair();
        server.queue_reliable(&Message::Left { player_id: 1 });
        let first = server.build_datagram(now, 1, |_| vec![]);
        server.queue_reliable(&Message::Left { player_id: 2 });
        let later = now + Duration::from_millis(500);
        // this one carries 1 again and 2; cut it down to 2 alone by delivering in the other order
        let both = server.build_datagram(later, 501, |_| vec![]);
        assert_eq!(
            client.open_datagram(later, 501, &both),
            Ok(vec![
                Message::Left { player_id: 1 },
                Message::Left { player_id: 2 }
            ])
        );
        // the old datagram with 1 alone arrives late: nothing is delivered twice
        assert_eq!(client.open_datagram(later, 501, &first), Ok(vec![]));
    }

    #[test]
    fn the_round_trip_and_the_clock_offset_are_measured() {
        let (mut client, mut server, start) = pair();
        // the server's clock is 5000 ahead; each way takes 20 ms
        let ping = client.build_datagram(start, 100, |_| vec![]);
        let at_server = start + Duration::from_millis(20);
        server.open_datagram(at_server, 5120, &ping).unwrap();
        let reply_time = at_server + Duration::from_millis(7);
        let pong = server.build_datagram(reply_time, 5127, |_| vec![]);
        let back = reply_time + Duration::from_millis(20);
        client.open_datagram(back, 147, &pong).unwrap();
        assert_eq!(client.round_trip_ms, Some(40.0));
        assert_eq!(client.clock_offset_ms, Some(5000.0));
    }

    #[test]
    fn the_unreliable_part_is_told_its_space_and_what_doesnt_fit_is_left_out() {
        let (mut client, mut server, now) = pair();
        let mut told = 0;
        let datagram = client.build_datagram(now, 1, |space| {
            told = space;
            (0..100).map(|index| state(index as f32)).collect()
        });
        assert_eq!(told, MAX_PAYLOAD);
        assert!(datagram.len() <= MAX_DATAGRAM);
        let received = server.open_datagram(now, 1, &datagram).unwrap();
        assert_eq!(
            received.len(),
            MAX_PAYLOAD / (MESSAGE_HEADER_LENGTH + PlayerState::WIRE_LENGTH)
        );
    }

    #[test]
    fn a_datagram_is_dated_when_it_was_sent() {
        let (mut client, mut server, start) = pair();
        // the client's clock is 5000 ahead of the server's, and the way takes 40 ms each way
        let way = Duration::from_millis(40);
        let mut at = start;
        for round in 0..20u32 {
            let server_clock = 1000 + round * 100;
            let datagram = server.build_datagram(at, server_clock, |_| Vec::new());
            at += way;
            client
                .open_datagram(at, server_clock + 5040, &datagram)
                .unwrap();
            let datagram = client.build_datagram(at, server_clock + 5040, |_| Vec::new());
            at += way;
            server
                .open_datagram(at, server_clock + 80, &datagram)
                .unwrap();
            at += Duration::from_millis(20);
        }
        // the last one came at 2980 on the server's clock and left 40 ms before
        let sent = server.sent_at(2980, 500);
        assert!((2935..=2945).contains(&sent), "{sent}");
        // what it claims is bounded: no older than allowed, never after now
        assert_eq!(server.sent_at(2980 + 10_000, 500), 2980 + 10_000 - 500);
        assert_eq!(server.sent_at(2000, 500), 2000);
    }
}
