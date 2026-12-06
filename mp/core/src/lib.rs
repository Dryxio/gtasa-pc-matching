//! The multiplayer's network core: the connection, its lanes and encryption, and the messages. The server is built
//! on it and the game links it (mp/docs/architecture.md, decision 7), so the protocol exists once.

pub mod client;
pub mod conn;
pub mod crypto;
pub mod ffi;
pub mod handshake;
pub mod proto;
pub mod wire;
