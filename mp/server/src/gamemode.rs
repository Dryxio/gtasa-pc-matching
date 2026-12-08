//! The gamemode's host (mp/docs/architecture.md, decisions 9 and 10): the gamemode is a program of its own, run
//! beside the server, and never inside the tick. The server tells it what happens (events) and it tells the server
//! what to do (calls); a slow or crashing gamemode delays itself, not the players.
//!
//! The two talk over the program's standard input and output, a line of JSON each way (mp/schema/api.json names
//! every event and call; mp/sdk is the TypeScript side). What the gamemode writes that isn't such a line is its
//! log. A call that carries a `seq` is answered with `{"reply": seq}` and, when it couldn't be done, an `error`
//! that says why: a gamemode's author, a person or an agent, reads it.
//!
//! The program is Node running the gamemode's entry file (TypeScript as it is: Node strips the types). With
//! `watch`, Node starts it again whenever one of its files changes; each start says `hello` and is told the
//! players that are there.

use std::io::{self, BufRead, BufReader, Write};
use std::process::{Child, Command, Stdio};
use std::sync::mpsc::{channel, Receiver, Sender};
use std::time::{Duration, Instant};

use serde_json::{json, Value};

use sao_core::proto::{
    action, actor as actor_flags, camera, clean_chat, collisions, controls, handling, is_ped_model,
    pose_flags, Message, FULL_ARMOUR, FULL_HEALTH, MAX_SCRIPT_PART, MAX_WEATHER, PROTOCOL_VERSION,
};

use crate::{lock_vehicle, weapon, Server, EVERYBODY};

/// Every call a gamemode can make, as mp/schema/api.json names them (a test holds the two together).
pub const CALLS: [&str; 34] = [
    "hello",
    "message",
    "giveWeapon",
    "removeWeapons",
    "setHealth",
    "setArmour",
    "kill",
    "spawn",
    "place",
    "setPose",
    "setSkin",
    "setClock",
    "setWeather",
    "kick",
    "configure",
    "log",
    "setWorld",
    "mount",
    "hold",
    "watch",
    "unwatch",
    "mark",
    "script",
    "tell",
    "setPopulation",
    "setControls",
    "setCollisions",
    "actor",
    "setHandling",
    "camera",
    "fade",
    "record",
    "ghost",
    "lockVehicle",
];

/// Every event a gamemode is told, as mp/schema/api.json names them.
pub const EVENTS: [&str; 10] = [
    "start",
    "playerJoin",
    "playerLeave",
    "playerSpawn",
    "playerDeath",
    "playerChat",
    "playerCommand",
    "playerReached",
    "playerSignal",
    "state",
];

/// The bytes a base64 text stands for, or nothing if it isn't base64.
fn base64(text: &str) -> Option<Vec<u8>> {
    let mut bytes = Vec::with_capacity(text.len() / 4 * 3);
    let (mut held, mut bits) = (0u32, 0);
    for letter in text.bytes() {
        let value = match letter {
            b'A'..=b'Z' => letter - b'A',
            b'a'..=b'z' => letter - b'a' + 26,
            b'0'..=b'9' => letter - b'0' + 52,
            b'+' => 62,
            b'/' => 63,
            b'=' => break,
            _ => return None,
        };
        held = held << 6 | value as u32;
        bits += 6;
        if bits >= 8 {
            bits -= 8;
            bytes.push((held >> bits) as u8);
        }
    }
    Some(bytes)
}

/// The most calls taken from the gamemode in one tick: the rest wait for the next.
const CALLS_A_TICK: usize = 2000;
/// The gamemode is told where the players are every this many ticks (10 times a second).
const STATE_EVERY: u64 = 3;
/// How long after its program ended the gamemode is started again.
const RESTART_AFTER: Duration = Duration::from_secs(1);
/// The most bytes of one display script, and of all of them.
const MAX_SCRIPT: usize = 256 * 1024;
const MAX_SCRIPTS: usize = 1024 * 1024;

pub struct Host {
    entry: String,
    watch: bool,
    child: Child,
    to_host: Sender<String>,
    from_host: Receiver<String>,
    restart_at: Option<Instant>,
}

impl Host {
    pub fn start(entry: &str, watch: bool) -> io::Result<Self> {
        let node = std::env::var("SAO_NODE").unwrap_or_else(|_| "node".to_string());
        let mut command = Command::new(node);
        command.arg("--disable-warning=ExperimentalWarning");
        if watch {
            command.arg("--watch").arg("--watch-preserve-output");
        }
        let mut child = command
            .arg(entry)
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::inherit())
            .spawn()?;
        let mut input = child.stdin.take().expect("piped");
        let output = child.stdout.take().expect("piped");
        let (to_host, lines_out) = channel::<String>();
        let (lines_in, from_host) = channel::<String>();
        // neither pipe is ever read or written in the tick: a thread each
        std::thread::spawn(move || {
            while let Ok(mut line) = lines_out.recv() {
                line.push('\n');
                // what else is waiting goes in the same write
                let mut batch = line;
                while let Ok(mut more) = lines_out.try_recv() {
                    more.push('\n');
                    batch.push_str(&more);
                }
                if input.write_all(batch.as_bytes()).is_err() || input.flush().is_err() {
                    break;
                }
            }
        });
        std::thread::spawn(move || {
            for line in BufReader::new(output).lines() {
                match line {
                    Ok(line) => {
                        if lines_in.send(line).is_err() {
                            break;
                        }
                    }
                    Err(_) => break,
                }
            }
        });
        Ok(Self {
            entry: entry.to_string(),
            watch,
            child,
            to_host,
            from_host,
            restart_at: None,
        })
    }

    fn send(&self, value: Value) {
        let _ = self.to_host.send(value.to_string());
    }
}

impl Drop for Host {
    fn drop(&mut self) {
        let _ = self.child.kill();
        let _ = self.child.wait();
    }
}

fn number(call: &Value, key: &str) -> Result<f64, String> {
    call.get(key)
        .and_then(Value::as_f64)
        .filter(|number| number.is_finite())
        .ok_or_else(|| format!("`{key}` has to be a number"))
}

fn whole(call: &Value, key: &str, least: i64, most: i64) -> Result<i64, String> {
    let number = number(call, key)?;
    if number.fract() != 0.0 || number < least as f64 || number > most as f64 {
        return Err(format!(
            "`{key}` has to be a whole number from {least} to {most}, not {number}"
        ));
    }
    Ok(number as i64)
}

fn text<'a>(call: &'a Value, key: &str) -> Result<&'a str, String> {
    call.get(key)
        .and_then(Value::as_str)
        .ok_or_else(|| format!("`{key}` has to be a text"))
}

/// A gamemode's handling as the wire has it: every field by its number with its value's bits. The fields go by
/// handling.cfg's names; `bike`, `flying` and `boat` hold those vehicles' own, and three numbers together are an
/// x, a y and a z.
fn handling_fields(value: &Value) -> Result<Vec<(u8, u32)>, String> {
    fn add(
        fields: &mut Vec<(u8, u32)>,
        name: &str,
        value: &Value,
        scale: bool,
    ) -> Result<(), String> {
        if let Some(numbers) = value.as_array() {
            if numbers.len() != 3 {
                return Err(format!("`{name}` has to be [x, y, z]"));
            }
            for (number, axis) in numbers.iter().zip(["X", "Y", "Z"]) {
                add(fields, &format!("{name}{axis}"), number, scale)?;
            }
            return Ok(());
        }
        let Some(&(id, _, kind)) = handling::FIELDS.iter().find(|field| field.1 == name) else {
            return Err(format!(
                "`{name}` isn't a handling field (mp/core/src/proto.rs lists them)"
            ));
        };
        let (id, bits) = match (scale, kind, value) {
            (true, handling::Kind::Float, Value::Number(number)) => (
                id | handling::SCALE,
                (number.as_f64().unwrap_or(f64::NAN) as f32).to_bits(),
            ),
            (true, ..) => return Err(format!("`{name}` isn't a number to scale")),
            (false, handling::Kind::Float, Value::Number(number)) => {
                (id, (number.as_f64().unwrap_or(f64::NAN) as f32).to_bits())
            }
            (false, handling::Kind::Whole, Value::Bool(on)) => (id, *on as u32),
            (false, handling::Kind::Whole, Value::Number(number)) => match number.as_u64() {
                Some(whole) if whole <= u32::MAX as u64 => (id, whole as u32),
                _ => return Err(format!("`{name}` has to be a whole number")),
            },
            (false, handling::Kind::Letter, Value::String(letter)) if letter.len() == 1 => {
                (id, letter.as_bytes()[0].to_ascii_uppercase() as u32)
            }
            _ => return Err(format!("`{name}` isn't the kind of value that field takes")),
        };
        if !handling::valid(id, bits) {
            return Err(format!("`{name}` can't be {value}"));
        }
        fields.retain(|field| field.0 != id);
        fields.push((id, bits));
        Ok(())
    }
    fn all(fields: &mut Vec<(u8, u32)>, value: &Value, scale: bool) -> Result<(), String> {
        let Some(object) = value.as_object() else {
            return Err("`handling` has to be an object of handling.cfg's fields".into());
        };
        // what is set goes first, what is scaled after it
        for (name, value) in object {
            match (name.as_str(), value.as_object()) {
                ("scale", _) if !scale => {}
                ("bike" | "flying" | "boat", Some(group)) => {
                    for (inner, value) in group {
                        add(fields, &format!("{name}.{inner}"), value, scale)?;
                    }
                }
                _ => add(fields, name, value, scale)?,
            }
        }
        if let (false, Some(scaled)) = (scale, object.get("scale")) {
            all(fields, scaled, true)?;
        }
        Ok(())
    }
    let mut fields = Vec::new();
    all(&mut fields, value, false)?;
    Ok(fields)
}

/// `[x, y, z]`, in the world.
fn place_of(value: Option<&Value>, key: &str) -> Result<[f32; 3], String> {
    let numbers: Vec<f64> = value
        .and_then(Value::as_array)
        .map(|numbers| numbers.iter().filter_map(Value::as_f64).collect())
        .unwrap_or_default();
    match numbers[..] {
        [x, y, z] if [x, y, z].iter().all(|c| c.is_finite() && c.abs() < 20000.0) => {
            Ok([x as f32, y as f32, z as f32])
        }
        _ => Err(format!(
            "`{key}` has to be [x, y, z], each within 20000 of the map's middle"
        )),
    }
}

impl Server {
    /// Starts the gamemode whose entry file this is. From then on a line of chat that starts with a slash is the
    /// gamemode's to answer, not the server's test commands'.
    pub fn attach_gamemode(&mut self, entry: &str, watch: bool) -> io::Result<()> {
        self.gamemode = Some(Host::start(entry, watch)?);
        Ok(())
    }

    pub fn has_gamemode(&self) -> bool {
        self.gamemode.is_some()
    }

    fn tell_gamemode(&self, event: Value) {
        if let Some(host) = &self.gamemode {
            host.send(event);
        }
    }

    pub(crate) fn gamemode_joined(&self, player_id: u16, name: &str, identity: &str) {
        self.tell_gamemode(
            json!({"event": "playerJoin", "player": player_id, "name": name, "identity": identity}),
        );
    }

    pub(crate) fn gamemode_left(&self, player_id: u16, why: &str) {
        self.tell_gamemode(json!({"event": "playerLeave", "player": player_id, "reason": why}));
    }

    pub(crate) fn gamemode_spawned(&self, player_id: u16) {
        self.tell_gamemode(json!({"event": "playerSpawn", "player": player_id}));
    }

    pub(crate) fn gamemode_died(&self, player_id: u16, killer: u16, weapon: u8) {
        self.tell_gamemode(
            json!({"event": "playerDeath", "player": player_id, "killer": killer, "weapon": weapon}),
        );
    }

    pub(crate) fn gamemode_chat(&self, player_id: u16, text: &str) {
        self.tell_gamemode(json!({"event": "playerChat", "player": player_id, "text": text}));
    }

    /// What a player's display script says to the gamemode: passed on if it is JSON, and as the player's word.
    pub(crate) fn gamemode_signal(&self, player_id: u16, name: &str, data: &[u8]) {
        if let Ok(data) = serde_json::from_slice::<Value>(data) {
            self.tell_gamemode(
                json!({"event": "playerSignal", "player": player_id, "name": name, "data": data}),
            );
        }
    }

    /// The parts of a display script, for a player's game.
    fn script_parts(name: &str, source: &[u8]) -> Vec<Message> {
        let chunks: Vec<&[u8]> = source.chunks(MAX_SCRIPT_PART).collect();
        chunks
            .iter()
            .enumerate()
            .map(|(part, bytes)| Message::Script {
                name: name.to_string(),
                part: part as u16,
                parts: chunks.len() as u16,
                bytes: bytes.to_vec(),
            })
            .collect()
    }

    /// Sends a player that joined the gamemode's display scripts, and whether its game makes its own people.
    pub(crate) fn send_scripts(&mut self, player_id: u16) {
        let (peds, vehicles) = self.population;
        if !peds || !vehicles {
            self.outbox
                .push((player_id, Message::Population { peds, vehicles }));
        }
        for (name, source) in &self.scripts {
            for message in Self::script_parts(name, source) {
                self.outbox.push((player_id, message));
            }
        }
        for (&model, fields) in &self.handling {
            self.outbox.push((
                player_id,
                Message::Handling {
                    model,
                    fields: fields.clone(),
                },
            ));
        }
    }

    pub(crate) fn gamemode_reached(&self, player_id: u16, watch: u8, time: f64) {
        self.tell_gamemode(
            json!({"event": "playerReached", "player": player_id, "id": watch, "time": time}),
        );
    }

    pub(crate) fn gamemode_command(&self, player_id: u16, line: &str) {
        self.tell_gamemode(json!({"event": "playerCommand", "player": player_id, "line": line}));
    }

    /// What the gamemode is told when it starts: the players that are already there.
    fn gamemode_start(&self) -> Value {
        let players: Vec<Value> = self
            .players
            .values()
            .map(|player| json!({"id": player.id, "name": player.name, "identity": player.identity, "skin": player.skin, "alive": player.alive}))
            .collect();
        json!({"event": "start", "protocol": PROTOCOL_VERSION, "players": players})
    }

    /// Once a tick, before the tick: the gamemode's calls are done, and it's told where the players are.
    pub(crate) fn gamemode_step(&mut self, now: Instant) {
        let Some(host) = self.gamemode.as_mut() else {
            return;
        };
        // its program ended (it crashed, or was stopped): started again a moment later
        if host.restart_at.is_none() {
            if let Ok(Some(status)) = host.child.try_wait() {
                println!("server: the gamemode ended ({status}); starting it again");
                host.restart_at = Some(now + RESTART_AFTER);
            }
        }
        if host.restart_at.is_some_and(|when| now >= when) {
            let (entry, watch) = (host.entry.clone(), host.watch);
            match Host::start(&entry, watch) {
                Ok(started) => self.gamemode = Some(started),
                Err(error) => {
                    println!("server: the gamemode can't be started: {error}");
                    if let Some(host) = self.gamemode.as_mut() {
                        host.restart_at = Some(now + RESTART_AFTER * 5);
                    }
                }
            }
        }
        let mut lines = Vec::new();
        if let Some(host) = &self.gamemode {
            while lines.len() < CALLS_A_TICK {
                match host.from_host.try_recv() {
                    Ok(line) => lines.push(line),
                    Err(_) => break,
                }
            }
        }
        for line in lines {
            let call: Value = match serde_json::from_str(&line) {
                Ok(call @ Value::Object(_)) => call,
                _ => {
                    println!("gamemode: {line}");
                    continue;
                }
            };
            let Some(name) = call.get("call").and_then(Value::as_str) else {
                println!("gamemode: {line}");
                continue;
            };
            let done = self.gamemode_call(name, &call, now);
            if let Err(error) = &done {
                if self.verbose {
                    println!("server: the gamemode's {name} refused: {error}");
                }
            }
            if let Some(seq) = call.get("seq") {
                self.tell_gamemode(match done {
                    Ok(Value::Null) => json!({"reply": seq}),
                    Ok(value) => json!({"reply": seq, "value": value}),
                    Err(error) => json!({"reply": seq, "error": error}),
                });
            }
        }
        if self.tick % STATE_EVERY == 0 && !self.players.is_empty() {
            // [id, x, y, z, heading, health, armour, weapon, vehicle (0: on foot), alive, action]
            let players: Vec<Value> = self
                .players
                .values()
                .filter_map(|player| {
                    player.sample.map(|(state, _, _)| {
                        let vehicle = player.seat.map_or(0, |(vehicle, _)| vehicle);
                        json!([
                            player.id,
                            state.position[0],
                            state.position[1],
                            state.position[2],
                            state.heading,
                            player.health,
                            player.armour,
                            state.weapon,
                            vehicle,
                            player.alive as u8,
                            player.pose.0
                        ])
                    })
                })
                .collect();
            // the vehicles that have a driver: [id, driver, health, flags, up, speed]. `up` is how upright it
            // stands (1 on its wheels, 0 on its side, -1 on its roof), `speed` in metres a second
            let vehicles: Vec<Value> = self
                .vehicles
                .values()
                .filter(|vehicle| vehicle.seats[0] != 0)
                .map(|vehicle| {
                    let [x, y, _, _] = vehicle.state.rotation;
                    let speed = vehicle
                        .state
                        .velocity
                        .iter()
                        .map(|value| value * value)
                        .sum::<f32>()
                        .sqrt();
                    json!([
                        vehicle.id,
                        vehicle.seats[0],
                        vehicle.state.health,
                        vehicle.state.flags,
                        1.0 - 2.0 * (x * x + y * y),
                        speed
                    ])
                })
                .collect();
            self.tell_gamemode(json!({
                "event": "state",
                "time": self.clock_ms(),
                "players": players,
                "vehicles": vehicles
            }));
        }
    }

    fn gamemode_call(&mut self, name: &str, call: &Value, now: Instant) -> Result<Value, String> {
        // the player a call is about
        let player = |server: &mut Self| -> Result<u16, String> {
            let id = whole(call, "player", 1, u16::MAX as i64)? as u16;
            match server.player_by_id(id) {
                Some(_) => Ok(id),
                None => Err(format!("no player {id} (it left?)")),
            }
        };
        match name {
            "hello" => {
                // a gamemode that starts (again) has no display script yet: the games forget the old ones
                self.scripts.clear();
                self.outbox.push((
                    EVERYBODY,
                    Message::Script {
                        name: String::new(),
                        part: 0,
                        parts: 0,
                        bytes: Vec::new(),
                    },
                ));
                // nor anything the old one took from the players: their keys, their games' own people
                self.population = (true, true);
                for (model, _) in std::mem::take(&mut self.handling) {
                    self.outbox.push((
                        EVERYBODY,
                        Message::Handling {
                            model,
                            fields: Vec::new(),
                        },
                    ));
                }
                let mut solid_again = Vec::new();
                for player in self.players.values_mut() {
                    player.controls_off = 0;
                    if std::mem::take(&mut player.own_handling) {
                        player.connection.queue_reliable(&Message::Handling {
                            model: 0,
                            fields: Vec::new(),
                        });
                    }
                    if std::mem::take(&mut player.own_camera) {
                        player.connection.queue_reliable(&Message::Camera {
                            mode: camera::OWN,
                            position: [0.0; 3],
                            look_at: [0.0; 3],
                            target: 0,
                            fov: 0.0,
                            ms: 0,
                        });
                        player.connection.queue_reliable(&Message::CameraFade {
                            out: false,
                            ms: 0,
                            colour: [0; 3],
                        });
                    }
                    if std::mem::take(&mut player.collisions_off) != 0 {
                        solid_again.push(player.id);
                    }
                    for id in std::mem::take(&mut player.actors) {
                        player.connection.queue_reliable(&Message::Actor {
                            id,
                            model: 0,
                            position: [0.0; 3],
                            heading: 0.0,
                            flags: 0,
                        });
                    }
                }
                for player_id in solid_again {
                    self.outbox
                        .push((EVERYBODY, Message::Collisions { player_id, off: 0 }));
                }
                self.outbox.push((EVERYBODY, Message::Controls { off: 0 }));
                self.outbox.push((
                    EVERYBODY,
                    Message::Population {
                        peds: true,
                        vehicles: true,
                    },
                ));
                let start = self.gamemode_start();
                self.tell_gamemode(start);
                if self.verbose {
                    println!("server: the gamemode is in");
                }
            }
            "log" => println!("gamemode: {}", text(call, "text")?),
            "message" => {
                let to = match call.get("player") {
                    None | Some(Value::Null) => EVERYBODY,
                    Some(_) => player(self)?,
                };
                let line = clean_chat(text(call, "text")?);
                if line.is_empty() {
                    return Err("`text` is empty once cleaned".into());
                }
                self.outbox.push((
                    to,
                    Message::Chat {
                        player_id: 0,
                        text: line,
                    },
                ));
            }
            "giveWeapon" => {
                let id = player(self)?;
                let held = whole(call, "weapon", 0, 255)? as u8;
                let rounds = match call.get("rounds") {
                    None | Some(Value::Null) => 500,
                    Some(_) => whole(call, "rounds", 1, 9999)? as u32,
                };
                if !self.give_weapon(id, held, rounds) {
                    return Err(format!("{held} isn't a weapon the server knows"));
                }
                self.put(id, None);
            }
            "removeWeapons" => {
                let id = player(self)?;
                if let Some(player) = self.player_by_id(id) {
                    player.weapons.clear();
                    player.ammunition.clear();
                }
                self.put(id, None);
            }
            "setHealth" | "setArmour" => {
                let id = player(self)?;
                let amount = whole(call, "amount", 0, 100)? as u8;
                if name == "setHealth" && amount == 0 {
                    self.kill(id, 0, 0, now);
                    return Ok(Value::Null);
                }
                if let Some(player) = self.player_by_id(id) {
                    if !player.alive {
                        return Err(format!("player {id} is dead"));
                    }
                    if name == "setHealth" {
                        player.health = amount.min(FULL_HEALTH);
                    } else {
                        player.armour = amount.min(FULL_ARMOUR);
                    }
                }
                self.put(id, None);
            }
            "kill" => {
                let id = player(self)?;
                self.kill(id, 0, 0, now);
            }
            "spawn" => {
                let id = player(self)?;
                let at = match call.get("position") {
                    None | Some(Value::Null) => None,
                    Some(position) => Some((
                        place_of(Some(position), "position")?,
                        match call.get("heading") {
                            None | Some(Value::Null) => 0.0,
                            Some(_) => number(call, "heading")? as f32,
                        },
                    )),
                };
                self.respawn(id, at);
            }
            "place" => {
                let id = player(self)?;
                let position = place_of(call.get("position"), "position")?;
                let heading = match call.get("heading") {
                    None | Some(Value::Null) => 0.0,
                    Some(_) => number(call, "heading")? as f32,
                };
                if !self.player_by_id(id).is_some_and(|player| player.alive) {
                    return Err(format!("player {id} is dead"));
                }
                self.put(id, Some((position, heading)));
            }
            "setPose" => {
                let id = player(self)?;
                let what = match call.get("action") {
                    None | Some(Value::Null) => 0,
                    Some(_) => whole(call, "action", 0, action::PISS as i64)? as u8,
                };
                let library = call.get("library").and_then(Value::as_str).unwrap_or("");
                let animation = call.get("name").and_then(Value::as_str).unwrap_or("");
                if library.len() >= 24 || animation.len() >= 32 {
                    return Err(
                        "an animation's file is under 24 letters and its name under 32".into(),
                    );
                }
                if library.is_empty() != animation.is_empty() {
                    return Err("an animation is both `library` (its file) and `name`".into());
                }
                let mut flags = 0;
                for (key, flag) in [
                    ("loop", pose_flags::LOOP),
                    ("freeze", pose_flags::FREEZE),
                    ("moves", pose_flags::MOVES),
                    ("upperBody", pose_flags::UPPER_BODY),
                ] {
                    if call.get(key).and_then(Value::as_bool).unwrap_or(false) {
                        flags |= flag;
                    }
                }
                self.set_pose(id, what, flags, library, animation);
            }
            "setSkin" => {
                let id = player(self)?;
                let skin = whole(call, "skin", 0, u16::MAX as i64)? as u16;
                if !is_ped_model(skin) {
                    return Err(format!("{skin} isn't one of the game's peds"));
                }
                if let Some(player) = self.player_by_id(id) {
                    player.skin = skin;
                }
                self.outbox.push((
                    EVERYBODY,
                    Message::Skin {
                        player_id: id,
                        skin,
                    },
                ));
            }
            "setClock" => {
                let hour = whole(call, "hour", 0, 23)? as u32;
                let minute = match call.get("minute") {
                    None | Some(Value::Null) => 0,
                    Some(_) => whole(call, "minute", 0, 59)? as u32,
                };
                self.set_clock(hour, minute);
            }
            "setWeather" => {
                let weather = whole(call, "weather", 0, MAX_WEATHER as i64)? as u8;
                self.config.weathers = vec![weather];
                let world = self.world();
                self.outbox.push((EVERYBODY, world));
            }
            "kick" => {
                let id = player(self)?;
                let reason = call
                    .get("reason")
                    .and_then(Value::as_str)
                    .unwrap_or("kicked");
                let connection = self
                    .players
                    .iter()
                    .find(|(_, player)| player.id == id)
                    .map(|(connection, _)| *connection);
                if let Some(connection) = connection {
                    self.remove_player(connection, reason);
                }
            }
            "configure" => {
                if let Some(points) = call.get("spawnPoints").and_then(Value::as_array) {
                    let mut places = Vec::new();
                    for point in points {
                        let position = place_of(point.get("position"), "spawnPoints[].position")?;
                        let heading =
                            point.get("heading").and_then(Value::as_f64).unwrap_or(0.0) as f32;
                        places.push((position, heading));
                    }
                    self.config.spawn_points = places;
                }
                if let Some(loadout) = call.get("loadout").and_then(Value::as_array) {
                    let mut weapons = Vec::new();
                    for entry in loadout {
                        let held = whole(entry, "weapon", 0, 255)? as u8;
                        if weapon(held).is_none() {
                            return Err(format!("{held} isn't a weapon the server knows"));
                        }
                        let rounds = match entry.get("rounds") {
                            None | Some(Value::Null) => 500,
                            Some(_) => whole(entry, "rounds", 1, 9999)? as u16,
                        };
                        weapons.push((held, rounds));
                    }
                    weapons.truncate(sao_core::proto::MAX_LOADOUT);
                    self.config.loadout = weapons;
                }
                if call.get("armour").is_some_and(|armour| !armour.is_null()) {
                    self.config.armour = whole(call, "armour", 0, 100)? as u8;
                }
                if call.get("respawnMs").is_some_and(|delay| !delay.is_null()) {
                    self.config.respawn_delay =
                        Duration::from_millis(whole(call, "respawnMs", 0, 600_000)? as u64);
                }
            }
            "script" => {
                let name = text(call, "name")?;
                // an image's bytes come as base64 (`base64: true`): JSON has no bytes
                let decoded;
                let source = if call.get("base64").and_then(Value::as_bool) == Some(true) {
                    decoded = base64(text(call, "source")?).ok_or("`source` isn't base64")?;
                    &decoded[..]
                } else {
                    text(call, "source")?.as_bytes()
                };
                if name.is_empty() || name.len() > 60 {
                    return Err("a script's `name` is 1 to 60 letters".into());
                }
                let others: usize = self
                    .scripts
                    .iter()
                    .filter(|(known, _)| known != name)
                    .map(|(_, source)| source.len())
                    .sum();
                if source.is_empty()
                    || source.len() > MAX_SCRIPT
                    || others + source.len() > MAX_SCRIPTS
                {
                    return Err(format!(
                        "a display script is at most {MAX_SCRIPT} bytes, and all of them {MAX_SCRIPTS}"
                    ));
                }
                self.scripts.retain(|(known, _)| known != name);
                self.scripts.push((name.to_string(), source.to_vec()));
                for message in Self::script_parts(name, source) {
                    self.outbox.push((EVERYBODY, message));
                }
            }
            "tell" => {
                let to = match call.get("player") {
                    None | Some(Value::Null) => EVERYBODY,
                    Some(_) => player(self)?,
                };
                let name = text(call, "name")?;
                let data = call
                    .get("data")
                    .unwrap_or(&Value::Null)
                    .to_string()
                    .into_bytes();
                if name.is_empty() || name.len() > 60 || data.len() > MAX_SCRIPT_PART {
                    return Err(format!(
                        "`name` is 1 to 60 letters, and `data` at most {MAX_SCRIPT_PART} bytes as JSON"
                    ));
                }
                self.outbox.push((
                    to,
                    Message::Tell {
                        name: name.to_string(),
                        data,
                    },
                ));
            }
            "record" => {
                let id = player(self)?;
                let on = call.get("on").and_then(Value::as_bool).unwrap_or(true);
                let since = match call.get("since") {
                    None | Some(Value::Null) => 0,
                    Some(_) => whole(call, "since", 0, u32::MAX as i64)? as u32,
                };
                return Ok(json!(self.record(id, on, since)?));
            }
            "lockVehicle" => {
                let vehicle = whole(call, "vehicle", 1, u32::MAX as i64)? as u32;
                let locked = call.get("locked").and_then(Value::as_bool).unwrap_or(true);
                let keeper = match call.get("except") {
                    None | Some(Value::Null) => 0,
                    Some(_) => {
                        let id = whole(call, "except", 1, u16::MAX as i64)? as u16;
                        if self.player_by_id(id).is_none() {
                            return Err(format!("no player {id} (it left?)"));
                        }
                        id
                    }
                };
                if !lock_vehicle(
                    &mut self.vehicles,
                    &mut self.outbox,
                    vehicle,
                    locked.then_some(keeper),
                ) {
                    return Err(format!("no vehicle {vehicle}"));
                }
            }
            "ghost" => {
                let id = player(self)?;
                let ghost = whole(call, "id", 0, 255)? as u8;
                let recording = call.get("recording").and_then(Value::as_str).unwrap_or("");
                let (model, start_at) = if recording.is_empty() {
                    (0, 0)
                } else {
                    (
                        whole(call, "model", 0, u16::MAX as i64)? as u16,
                        whole(call, "startAt", 0, u32::MAX as i64)? as u32,
                    )
                };
                self.ghost(id, ghost, model, recording, start_at)?;
            }
            "setControls" => {
                let id = player(self)?;
                let allowed = |name: &str| call.get(name).and_then(Value::as_bool).unwrap_or(true);
                let mut off = 0;
                if !allowed("exitVehicle") {
                    off |= controls::EXIT_VEHICLE;
                }
                if !allowed("enterVehicle") {
                    off |= controls::ENTER_VEHICLE;
                }
                if !allowed("fire") {
                    off |= controls::FIRE;
                }
                if !allowed("aim") {
                    off |= controls::AIM;
                }
                if !allowed("switchWeapon") {
                    off |= controls::SWITCH_WEAPON;
                }
                if let Some(player) = self.player_by_id(id) {
                    player.controls_off = off;
                }
                self.outbox.push((id, Message::Controls { off }));
            }
            "setCollisions" => {
                let id = player(self)?;
                let solid = |name: &str| call.get(name).and_then(Value::as_bool).unwrap_or(true);
                let mut off = 0;
                if !solid("players") {
                    off |= collisions::PLAYERS;
                }
                if !solid("vehicles") {
                    off |= collisions::VEHICLES;
                }
                let changed = self.player_by_id(id).is_some_and(|player| {
                    std::mem::replace(&mut player.collisions_off, off) != off
                });
                if changed {
                    self.outbox
                        .push((EVERYBODY, Message::Collisions { player_id: id, off }));
                }
            }
            "setHandling" => {
                let fields = match call.get("handling") {
                    None | Some(Value::Null) => Vec::new(),
                    Some(value) => handling_fields(value)?,
                };
                match call.get("player") {
                    None | Some(Value::Null) => {
                        let model = whole(call, "model", 400, 611)? as u16;
                        if fields.is_empty() {
                            self.handling.remove(&model);
                        } else {
                            self.handling.insert(model, fields.clone());
                        }
                        self.outbox
                            .push((EVERYBODY, Message::Handling { model, fields }));
                    }
                    Some(_) => {
                        let id = player(self)?;
                        if let Some(player) = self.player_by_id(id) {
                            player.own_handling = !fields.is_empty();
                        }
                        self.outbox
                            .push((id, Message::Handling { model: 0, fields }));
                    }
                }
            }
            "camera" => {
                let id = player(self)?;
                let given = |name: &str| !matches!(call.get(name), None | Some(Value::Null));
                let other = |server: &mut Server, name: &str| -> Result<u16, String> {
                    let other = whole(call, name, 1, u16::MAX as i64)? as u16;
                    match server.player_by_id(other) {
                        Some(_) => Ok(other),
                        None => Err(format!("no player {other} (it left?)")),
                    }
                };
                let (mode, target) = if given("shake") {
                    (camera::SHAKE, 0)
                } else if given("follow") {
                    (camera::FOLLOW, other(self, "follow")?)
                } else if given("watch") {
                    (camera::WATCH, other(self, "watch")?)
                } else if given("position") {
                    (camera::FIXED, 0)
                } else {
                    (camera::OWN, 0)
                };
                let position = match mode {
                    camera::FIXED | camera::WATCH => place_of(call.get("position"), "position")?,
                    _ => [0.0; 3],
                };
                let look_at = match mode {
                    camera::FIXED => place_of(call.get("lookAt"), "lookAt")?,
                    _ => [0.0; 3],
                };
                let fov = if mode == camera::SHAKE {
                    (number(call, "shake")? as f32).clamp(0.0, 100.0)
                } else if given("fov") {
                    (number(call, "fov")? as f32).clamp(1.0, 170.0)
                } else {
                    0.0
                };
                let ms = if given("ms") {
                    whole(call, "ms", 0, u16::MAX as i64)? as u16
                } else {
                    0
                };
                if let Some(player) = self.player_by_id(id) {
                    if mode != camera::SHAKE {
                        player.own_camera = mode != camera::OWN;
                    }
                }
                self.outbox.push((
                    id,
                    Message::Camera {
                        mode,
                        position,
                        look_at,
                        target,
                        fov,
                        ms,
                    },
                ));
            }
            "fade" => {
                let id = player(self)?;
                let out = call.get("out").and_then(Value::as_bool).unwrap_or(true);
                let ms = match call.get("ms") {
                    None | Some(Value::Null) => 1000,
                    Some(_) => whole(call, "ms", 0, u16::MAX as i64)? as u16,
                };
                let mut colour = [0u8; 3];
                if let Some(given) = call.get("colour").and_then(Value::as_array) {
                    for (channel, value) in colour.iter_mut().zip(given) {
                        *channel = value.as_u64().unwrap_or(0).min(255) as u8;
                    }
                }
                if let Some(player) = self.player_by_id(id) {
                    player.own_camera |= out;
                }
                self.outbox
                    .push((id, Message::CameraFade { out, ms, colour }));
            }
            "actor" => {
                let id = player(self)?;
                let actor = whole(call, "id", 0, 255)? as u8;
                let model = match call.get("model") {
                    None | Some(Value::Null) => 0,
                    Some(_) => whole(call, "model", 0, u16::MAX as i64)? as u16,
                };
                let (position, heading) = if model == 0 {
                    ([0.0; 3], 0.0)
                } else {
                    if !is_ped_model(model) {
                        return Err(format!("{model} isn't one of the game's peds"));
                    }
                    let heading = match call.get("heading") {
                        None | Some(Value::Null) => 0.0,
                        Some(_) => number(call, "heading")? as f32,
                    };
                    (place_of(call.get("position"), "position")?, heading)
                };
                let solid = call.get("solid").and_then(Value::as_bool).unwrap_or(false);
                let Some(player) = self.player_by_id(id) else {
                    return Err("no such player".into());
                };
                player.actors.retain(|&shown| shown != actor);
                if model != 0 {
                    player.actors.push(actor);
                }
                player.connection.queue_reliable(&Message::Actor {
                    id: actor,
                    model,
                    position,
                    heading,
                    flags: if solid { actor_flags::SOLID } else { 0 },
                });
            }
            "setPopulation" => {
                let to = match call.get("player") {
                    None | Some(Value::Null) => EVERYBODY,
                    Some(_) => player(self)?,
                };
                let peds = call.get("peds").and_then(Value::as_bool).unwrap_or(true);
                let vehicles = call
                    .get("vehicles")
                    .and_then(Value::as_bool)
                    .unwrap_or(true);
                if to == EVERYBODY {
                    self.population = (peds, vehicles);
                }
                self.outbox
                    .push((to, Message::Population { peds, vehicles }));
            }
            "setWorld" => {
                let id = player(self)?;
                let world = whole(call, "world", 0, u32::MAX as i64)? as u32;
                self.set_world(id, world);
            }
            "mount" => {
                let id = player(self)?;
                let model = whole(call, "model", 0, u16::MAX as i64)? as u16;
                let place = match call.get("position") {
                    None | Some(Value::Null) => None,
                    Some(position) => Some((
                        place_of(Some(position), "position")?,
                        match call.get("heading") {
                            None | Some(Value::Null) => 0.0,
                            Some(_) => number(call, "heading")? as f32,
                        },
                    )),
                };
                let mut colours = [0u8; 2];
                if let Some(given) = call.get("colours").and_then(Value::as_array) {
                    for (colour, value) in colours.iter_mut().zip(given) {
                        *colour = value
                            .as_u64()
                            .filter(|&value| value <= 255)
                            .ok_or("`colours` are two of the game's car colours, 0 to 255")?
                            as u8;
                    }
                }
                self.mount(id, model, place, colours)?;
            }
            "hold" => {
                let id = player(self)?;
                let on = call.get("on").and_then(Value::as_bool).unwrap_or(true);
                let after = match call.get("afterMs") {
                    None | Some(Value::Null) => 0,
                    Some(_) => whole(call, "afterMs", 0, 60_000)? as u64,
                };
                return Ok(json!(self.hold(
                    id,
                    on,
                    Duration::from_millis(after),
                    now
                )?));
            }
            "watch" => {
                let id = player(self)?;
                let watch = whole(call, "id", 0, 255)? as u8;
                let place = place_of(call.get("position"), "position")?;
                let radius = number(call, "radius")? as f32;
                if !(0.1..=1000.0).contains(&radius) {
                    return Err("`radius` is from 0.1 to 1000".into());
                }
                self.watch(id, watch, place, radius)?;
            }
            "unwatch" => {
                let id = player(self)?;
                let watch = match call.get("id") {
                    None | Some(Value::Null) => None,
                    Some(_) => Some(whole(call, "id", 0, 255)? as u8),
                };
                self.unwatch(id, watch);
            }
            "mark" => {
                let id = player(self)?;
                let mark = whole(call, "id", 0, 255)? as u8;
                let kind = whole(call, "kind", 0, 255)? as u8;
                let (position, toward, size) = if kind == 0 {
                    ([0.0; 3], [0.0; 3], 0.0)
                } else {
                    let position = place_of(call.get("position"), "position")?;
                    let toward = match call.get("toward") {
                        None | Some(Value::Null) => position,
                        Some(toward) => place_of(Some(toward), "toward")?,
                    };
                    let size = match call.get("size") {
                        None | Some(Value::Null) => 6.0,
                        Some(_) => number(call, "size")? as f32,
                    };
                    (position, toward, size.clamp(0.5, 100.0))
                };
                self.mark(id, mark, kind, position, toward, size)?;
            }
            _ => {
                return Err(format!(
                    "no call named {name} (mp/schema/api.json lists them)"
                ))
            }
        }
        Ok(Value::Null)
    }
}
