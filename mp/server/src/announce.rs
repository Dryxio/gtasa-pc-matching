//! The server says it is there to a directory of games (mp/directory), so the launcher's catalogue shows the game
//! it runs and sends players to it.
//!
//! `$SAO_DIRECTORY` is the directory (`https://…`), `$SAO_GAME` the game's id there and `$SAO_GAME_KEY` its key,
//! both given when the game was made (the launcher's Create page). `$SAO_PUBLIC_HOST` is the name or address
//! players reach this server at, when it isn't the one it speaks to the directory from. None of the first three:
//! the server is in no catalogue, and is joined by its address as before.
//!
//! It is said again every few seconds from a thread of its own: a directory that is slow or down never holds a
//! tick, and the players already in play on.

use std::sync::atomic::{AtomicU32, Ordering};
use std::sync::Arc;
use std::thread;
use std::time::Duration;

const EVERY: Duration = Duration::from_secs(10);

pub struct Announce {
    pub directory: String,
    pub game: String,
    pub key: String,
    pub host: Option<String>,
    pub port: u16,
    pub capacity: u32,
}

impl Announce {
    /// What the environment says, or nothing; an error when only part of it is there.
    pub fn from_environment(port: u16, capacity: u32) -> Result<Option<Self>, String> {
        let get = |name: &str| {
            std::env::var(name)
                .ok()
                .filter(|value| !value.trim().is_empty())
        };
        match (get("SAO_DIRECTORY"), get("SAO_GAME"), get("SAO_GAME_KEY")) {
            (None, None, None) => Ok(None),
            (Some(directory), Some(game), Some(key)) => Ok(Some(Announce {
                directory: directory.trim_end_matches('/').to_string(),
                game,
                key,
                host: get("SAO_PUBLIC_HOST"),
                port,
                capacity,
            })),
            _ => Err("$SAO_DIRECTORY, $SAO_GAME and $SAO_GAME_KEY go together".into()),
        }
    }

    fn say(&self, players: u32) -> Result<String, String> {
        let mut body = serde_json::json!({
            "game": self.game, "key": self.key, "port": self.port, "players": players,
            "capacity": self.capacity, "protocol": sao_core::proto::PROTOCOL_VERSION,
        });
        if let Some(host) = &self.host {
            body["host"] = serde_json::json!(host);
        }
        match ureq::post(&format!("{}/v1/announce", self.directory))
            .timeout(Duration::from_secs(5))
            .send_json(body)
        {
            Ok(answer) => answer
                .into_json::<serde_json::Value>()
                .ok()
                .and_then(|value| value["address"].as_str().map(str::to_string))
                .ok_or_else(|| "an answer that isn't the directory's".to_string()),
            Err(ureq::Error::Status(status, answer)) => Err(format!(
                "refused ({status}): {}",
                answer.into_string().unwrap_or_default().trim()
            )),
            Err(error) => Err(error.to_string()),
        }
    }

    /// Says so now and every ten seconds, with the count of players kept in `players`. What changes is printed
    /// once: listed, then each time the directory stops or starts answering.
    pub fn start(self, players: Arc<AtomicU32>) {
        thread::spawn(move || {
            let mut last: Option<Result<String, String>> = None;
            loop {
                let said = self.say(players.load(Ordering::Relaxed));
                if last.as_ref() != Some(&said) {
                    match &said {
                        Ok(address) => println!(
                            "server: listed in {} as {}, at {address}",
                            self.directory, self.game
                        ),
                        Err(error) => {
                            eprintln!("server: the directory {}: {error}", self.directory)
                        }
                    }
                }
                last = Some(said);
                thread::sleep(EVERY);
            }
        });
    }
}
