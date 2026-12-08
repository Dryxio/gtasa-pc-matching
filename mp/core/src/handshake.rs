//! The four datagrams that open a connection (mp/docs/security.md, "The connection"):
//!
//! 1. `HELLO`, client to server: the protocol version and the client's public key, padded to the largest datagram
//!    so that no reply is bigger than what asked for it.
//! 2. `COOKIE`, server to client: the server's public key, the server's time and a keyed hash of the client's
//!    address, key and that time. The server keeps nothing.
//! 3. `CONNECT`, client to server: the key, time and hash again, which prove the client receives at its address,
//!    and the player's name, encrypted. Only now does the server make a connection.
//! 4. `ACCEPT`, server to client: the connection's id, encrypted.
//!
//! Both encrypted parts use datagram number 0 of their direction; data starts at 1.

use crate::crypto::{Cipher, COOKIE_LENGTH, IDENTITY_PROOF_LENGTH, PUBLIC_KEY_LENGTH};
use crate::proto::{packet, MAX_DATAGRAM, PROTOCOL_VERSION};
use crate::wire::{Reader, WireResult, Writer};

pub const HELLO_LENGTH: usize = MAX_DATAGRAM;
/// how long a cookie is good for, in seconds
pub const COOKIE_LIFETIME: u32 = 10;
const CONNECT_HEADER_LENGTH: usize = 1 + PUBLIC_KEY_LENGTH + 4 + COOKIE_LENGTH;

pub fn build_hello(client_public: &[u8; PUBLIC_KEY_LENGTH]) -> Vec<u8> {
    let mut writer = Writer::new();
    writer.u8(packet::HELLO);
    writer.u32(PROTOCOL_VERSION);
    writer.bytes(client_public);
    let mut datagram = writer.into_vec();
    datagram.resize(HELLO_LENGTH, 0);
    datagram
}

pub struct Hello {
    pub version: u32,
    pub client_public: [u8; PUBLIC_KEY_LENGTH],
}

/// `None` for anything that isn't a full-size hello: a short one is never answered
pub fn parse_hello(datagram: &[u8]) -> Option<Hello> {
    if datagram.len() != HELLO_LENGTH || datagram[0] != packet::HELLO {
        return None;
    }
    let mut reader = Reader::new(&datagram[1..]);
    Some(Hello {
        version: reader.u32().ok()?,
        client_public: reader.array().ok()?,
    })
}

pub struct Cookie {
    pub server_public: [u8; PUBLIC_KEY_LENGTH],
    pub time: u32,
    pub cookie: [u8; COOKIE_LENGTH],
}

pub fn build_cookie(cookie: &Cookie) -> Vec<u8> {
    let mut writer = Writer::new();
    writer.u8(packet::COOKIE);
    writer.bytes(&cookie.server_public);
    writer.u32(cookie.time);
    writer.bytes(&cookie.cookie);
    writer.into_vec()
}

pub fn parse_cookie(datagram: &[u8]) -> Option<Cookie> {
    if datagram.first() != Some(&packet::COOKIE) {
        return None;
    }
    let mut reader = Reader::new(&datagram[1..]);
    let cookie = Cookie {
        server_public: reader.array().ok()?,
        time: reader.u32().ok()?,
        cookie: reader.array().ok()?,
    };
    reader.is_empty().then_some(cookie)
}

pub fn build_connect(
    client_public: &[u8; PUBLIC_KEY_LENGTH],
    time: u32,
    cookie: &[u8; COOKIE_LENGTH],
    cipher: &Cipher,
    name: &str,
    identity: Option<&Identity>,
) -> Vec<u8> {
    let mut writer = Writer::new();
    writer.u8(packet::CONNECT);
    writer.bytes(client_public);
    writer.u32(time);
    writer.bytes(cookie);
    let mut plain = Writer::new();
    plain.short_string(name);
    if let Some(identity) = identity {
        plain.bytes(&identity.public);
        plain.bytes(&identity.proof);
    }
    let sealed = cipher.seal(0, writer.as_slice(), plain.as_slice());
    writer.bytes(&sealed);
    writer.into_vec()
}

/// The identity a `CONNECT` claims: its public key, and the proof for this connection (crypto::identity_proof over
/// `identity_context`).
pub struct Identity {
    pub public: [u8; PUBLIC_KEY_LENGTH],
    pub proof: [u8; IDENTITY_PROOF_LENGTH],
}

/// What an identity's proof is made for: this client key, this server, this cookie.
pub fn identity_context(
    client_public: &[u8; PUBLIC_KEY_LENGTH],
    server_public: &[u8; PUBLIC_KEY_LENGTH],
    cookie: &[u8; COOKIE_LENGTH],
) -> Vec<u8> {
    [&client_public[..], &server_public[..], &cookie[..]].concat()
}

/// A `CONNECT` before anything is checked: the server checks the cookie first, and only then derives keys and
/// opens `sealed`.
pub struct Connect<'a> {
    pub client_public: [u8; PUBLIC_KEY_LENGTH],
    pub time: u32,
    pub cookie: [u8; COOKIE_LENGTH],
    header: &'a [u8],
    sealed: &'a [u8],
}

pub fn parse_connect(datagram: &[u8]) -> Option<Connect<'_>> {
    if datagram.len() < CONNECT_HEADER_LENGTH
        || datagram.len() > MAX_DATAGRAM
        || datagram[0] != packet::CONNECT
    {
        return None;
    }
    let (header, sealed) = datagram.split_at(CONNECT_HEADER_LENGTH);
    let mut reader = Reader::new(&header[1..]);
    Some(Connect {
        client_public: reader.array().ok()?,
        time: reader.u32().ok()?,
        cookie: reader.array().ok()?,
        header,
        sealed,
    })
}

impl Connect<'_> {
    /// the player's name and the identity it claims (not checked here), if the encrypted part was made with the
    /// keys this exchange gives
    pub fn open(&self, cipher: &Cipher) -> Option<(String, Option<Identity>)> {
        let plain = cipher.open(0, self.header, self.sealed)?;
        let mut reader = Reader::new(&plain);
        let name: WireResult<String> = reader.short_string();
        let name = name.ok()?;
        if reader.is_empty() {
            return Some((name, None));
        }
        let identity = Identity {
            public: reader.array().ok()?,
            proof: reader.array().ok()?,
        };
        reader.is_empty().then_some((name, Some(identity)))
    }
}

pub fn build_accept(connection_id: u32, cipher: &Cipher) -> Vec<u8> {
    let header = [packet::ACCEPT];
    let mut datagram = header.to_vec();
    datagram.extend_from_slice(&cipher.seal(0, &header, &connection_id.to_le_bytes()));
    datagram
}

pub fn parse_accept(datagram: &[u8], cipher: &Cipher) -> Option<u32> {
    if datagram.first() != Some(&packet::ACCEPT) {
        return None;
    }
    let plain = cipher.open(0, &datagram[..1], &datagram[1..])?;
    Some(u32::from_le_bytes(plain.try_into().ok()?))
}

pub fn build_reject(reason: u8) -> Vec<u8> {
    vec![packet::REJECT, reason]
}

pub fn parse_reject(datagram: &[u8]) -> Option<u8> {
    match datagram {
        [packet::REJECT, reason] => Some(*reason),
        _ => None,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::crypto::{derive_session_keys, Direction, KeyPair};

    #[test]
    fn hello_is_full_size_and_parses() {
        let datagram = build_hello(&[9; 32]);
        assert_eq!(datagram.len(), MAX_DATAGRAM);
        let hello = parse_hello(&datagram).unwrap();
        assert_eq!(hello.version, PROTOCOL_VERSION);
        assert_eq!(hello.client_public, [9; 32]);
        assert!(
            parse_hello(&datagram[..100]).is_none(),
            "a short hello is never answered"
        );
    }

    #[test]
    fn no_reply_is_bigger_than_a_hello() {
        let cookie = build_cookie(&Cookie {
            server_public: [1; 32],
            time: 5,
            cookie: [2; 32],
        });
        assert!(cookie.len() < HELLO_LENGTH);
        assert!(build_reject(1).len() < HELLO_LENGTH);
        let parsed = parse_cookie(&cookie).unwrap();
        assert_eq!(
            (parsed.server_public, parsed.time, parsed.cookie),
            ([1; 32], 5, [2; 32])
        );
    }

    #[test]
    fn connect_and_accept_need_the_exchanged_keys() {
        let client = KeyPair::generate();
        let server = KeyPair::generate();
        let keys =
            derive_session_keys(&client, &server.public, &client.public, &server.public).unwrap();
        let client_cipher = Cipher::new(&keys, Direction::ClientToServer);
        let server_cipher = Cipher::new(&keys, Direction::ServerToClient);

        let datagram = build_connect(&client.public, 77, &[3; 32], &client_cipher, "Ryder", None);
        let connect = parse_connect(&datagram).unwrap();
        assert_eq!(
            (connect.client_public, connect.time, connect.cookie),
            (client.public, 77, [3; 32])
        );
        assert_eq!(
            connect
                .open(&server_cipher)
                .map(|(name, _)| name)
                .as_deref(),
            Some("Ryder")
        );

        // an identity: the proof the client makes is the one the server makes, for this connection only
        let identity = KeyPair::generate();
        let context = identity_context(&client.public, &server.public, &[3; 32]);
        let proof = crate::crypto::identity_proof(&identity, &server.public, &context).unwrap();
        let claimed = Identity {
            public: identity.public,
            proof,
        };
        let with = build_connect(
            &client.public,
            77,
            &[3; 32],
            &client_cipher,
            "Ryder",
            Some(&claimed),
        );
        let (_, opened) = parse_connect(&with).unwrap().open(&server_cipher).unwrap();
        let opened = opened.unwrap();
        let expected = crate::crypto::identity_proof(&server, &opened.public, &context).unwrap();
        assert!(crate::crypto::same_proof(&expected, &opened.proof));
        let elsewhere = identity_context(&client.public, &server.public, &[4; 32]);
        let other = crate::crypto::identity_proof(&server, &opened.public, &elsewhere).unwrap();
        assert!(!crate::crypto::same_proof(&other, &opened.proof));

        let mut changed = datagram.clone();
        changed[40] ^= 1; // the time, which is authenticated though in clear
        assert!(parse_connect(&changed)
            .unwrap()
            .open(&server_cipher)
            .is_none());

        let accept = build_accept(0xabcd, &server_cipher);
        assert_eq!(parse_accept(&accept, &client_cipher), Some(0xabcd));
        let stranger = KeyPair::generate();
        let other =
            derive_session_keys(&stranger, &server.public, &stranger.public, &server.public)
                .unwrap();
        assert_eq!(
            parse_accept(&accept, &Cipher::new(&other, Direction::ClientToServer)),
            None
        );
    }
}
