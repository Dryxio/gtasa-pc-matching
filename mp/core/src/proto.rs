//! The protocol's constants and messages. These types are the protocol: the server and the game both use this file,
//! so there is nothing to keep in step (mp/docs/architecture.md, decision 7).

use crate::wire::{Reader, WireError, WireResult, Writer};

/// Checked in the handshake: a client built from another version of this file is refused.
pub const PROTOCOL_VERSION: u32 = 26;
/// The largest datagram either side sends, which fits any path's MTU.
pub const MAX_DATAGRAM: usize = 1200;
/// Server ticks, and the most a client sends its own state, a second.
pub const TICK_RATE: u32 = 30;
/// A connection that hears nothing for this long is closed.
pub const TIMEOUT_MS: u64 = 10_000;
pub const MAX_NAME_CHARS: usize = 24;
/// The longest line of chat, in characters (and 255 bytes on the wire: an emoji is 4 or more).
pub const MAX_CHAT_CHARS: usize = 120;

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

/// `PlayerState::keys`: the driver's keys that are held, as states. What they do is the vehicle's: the two that
/// turn an aircraft about its mast or its fin, and the one under the second stick (a car's hydraulics, an
/// aeroplane's landing gear).
pub mod drive_keys {
    pub const TURN_LEFT: u8 = 1 << 0;
    pub const TURN_RIGHT: u8 = 1 << 1;
    pub const SPECIAL: u8 = 1 << 2;
    pub const ALL: u8 = TURN_LEFT | TURN_RIGHT | SPECIAL;
}

/// `PlayerState::flags`: what the player is doing, as its own game has it (a state, not a key press, so a lost
/// datagram loses nothing).
pub mod state_flags {
    pub const SPRINT: u16 = 1 << 0;
    pub const DUCK: u16 = 1 << 1;
    pub const JUMP: u16 = 1 << 2;
    /// sat in a vehicle: `vehicle_id` and `seat` say where, and position and velocity are the vehicle's
    pub const VEHICLE: u16 = 1 << 3;
    pub const HANDBRAKE: u16 = 1 << 4;
    /// on foot, getting into `vehicle_id` by `seat`'s door: the seat is asked for from here
    pub const ENTERING: u16 = 1 << 5;
    /// with VEHICLE: still in its seat and getting out of it. The seat is the player's until it's on foot.
    pub const LEAVING: u16 = 1 << 6;
    /// every bit that means something: a sample with another set is refused
    /// its gun is up: `aim` is the place it points at
    pub const AIMING: u16 = 1 << 7;
    /// with AIMING: it's firing. With VEHICLE: it's firing from its seat, to the side it looks to (a rider,
    /// ahead too)
    pub const FIRING: u16 = 1 << 8;
    /// its gun is being reloaded
    pub const RELOADING: u16 = 1 << 9;
    /// it's fighting with its hands or what it holds in them: `fight` and `strike` say how
    pub const FIGHTING: u16 = 1 << 10;
    /// with VEHICLE: it looks out of its left side, where it fires from there
    pub const LOOK_LEFT: u16 = 1 << 11;
    /// with VEHICLE: it looks out of its right side
    pub const LOOK_RIGHT: u16 = 1 << 12;
    /// its body is at something walking doesn't cover (climbing, swimming, down on the ground): `body` says
    /// what, and `pitch` how it leans under water
    pub const BODY: u16 = 1 << 13;
    /// it reacted to a hit not long ago: `reaction`, `reaction_group` and `reaction_count` say how
    pub const REACTION: u16 = 1 << 14;
    /// on foot, standing on a vehicle: `surf_vehicle` says which and `surf_offset` where on it
    pub const SURF: u16 = 1 << 15;
    pub const ALL: u16 = SPRINT
        | DUCK
        | JUMP
        | VEHICLE
        | HANDBRAKE
        | ENTERING
        | LEAVING
        | AIMING
        | FIRING
        | RELOADING
        | FIGHTING
        | LOOK_LEFT
        | LOOK_RIGHT
        | BODY
        | REACTION
        | SURF;
}

/// `PlayerState::move_amount` at a stick pushed all the way.
pub const MOVE_AMOUNT_FULL: u16 = 128;

/// The seats of a vehicle: 0 is the driver's, the rest are passengers'.
pub const MAX_SEATS: u8 = 9;

/// Where a player is, how it moves and what it's asking its character to do. Plain floats; packing to the bits
/// each field needs comes later.
///
/// `position`, `velocity` and `heading` are where the player's own game has it: what the others correct to.
/// `move_heading`, `move_amount` and `flags` are its commands, which the others' games play on a player of their
/// own so that it's animated as the game animates a player. They change what a player looks like to the others,
/// never where it is.
#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct PlayerState {
    pub position: [f32; 3],
    pub velocity: [f32; 3],
    pub heading: f32,
    /// the heading the player is steering towards, in the world
    pub move_heading: f32,
    pub flags: u16,
    /// how far the stick is pushed, 0 to `MOVE_AMOUNT_FULL`
    pub move_amount: u16,
    // The vehicle the player is in or getting into, when `flags` has VEHICLE or ENTERING; not on the wire
    // otherwise. The vehicle itself is a thing of its own (`VehicleState`), sent by the game that simulates it.
    /// the server's id for the vehicle
    pub vehicle_id: u32,
    /// 0 for the driver's
    pub seat: u8,
    /// the driver's commands: steering -128 (left) to 127, the two pedals 0 to 255
    pub steer: i8,
    pub gas: u8,
    pub brake: u8,
    /// the driver's other commands. Its lean, -128 (forward) to 127 (back): a bike's rider's, an aircraft's nose
    /// down and up
    pub lean: i8,
    /// the second stick, right and down positive: hydraulics, a turret, a tow truck's arm, a jet's nozzles
    pub stick: [i8; 2],
    /// `drive_keys`
    pub keys: u8,
    /// the weapon in its hands, as the game numbers them (0 for none)
    pub weapon: u8,
    /// from a client, the health its own game has left it (it can say it's hurt, never that it's healed); from
    /// the server, the player's health as the server has it. 0 is dead.
    pub health: u8,
    /// its armour, as its health: its game can say it has less, and the server says what it has. 0 to
    /// `FULL_ARMOUR`.
    pub armour: u8,
    /// when `flags` has FIGHTING (not on the wire otherwise): what its fight is doing, as the game numbers a
    /// fight's commands (idle, block, the attacks), 0 to `MAX_FIGHT_COMMAND`
    pub fight: u8,
    /// with `fight`: counts its strikes, so that each is played once
    pub strike: u8,
    /// the place in the world its gun points at, when `flags` has AIMING; not on the wire otherwise
    pub aim: [f32; 3],
    /// when `flags` has BODY (not on the wire otherwise): what its body is at, one of `body`'s, 1 to `MAX_BODY`
    pub body: u8,
    /// with `body`: how far it leans up or down under water, -127 (straight down) to 127 (straight up)
    pub pitch: i8,
    /// when `flags` has REACTION (not on the wire otherwise): the animation it reacted to a hit with, as the
    /// game numbers them; `REACTION_FALLS` set when it went down with it
    pub reaction: u16,
    /// with `reaction`: the game's group of animations it is of
    pub reaction_group: u8,
    /// with `reaction`: counts its reactions, so that each is played once
    pub reaction_count: u8,
    /// when `flags` has SURF (not on the wire otherwise): the vehicle it stands on, and where from the vehicle's
    /// middle, in the vehicle's own axes
    pub surf_vehicle: u32,
    pub surf_offset: [f32; 3],
}

/// `PlayerState::body`: what a body is at beyond walking, running, ducking and jumping.
pub mod body {
    pub const CLIMB: u8 = 1;
    pub const SWIM_IDLE: u8 = 2;
    pub const SWIM_BREAST: u8 = 3;
    pub const SWIM_CRAWL: u8 = 4;
    pub const SWIM_DIVE: u8 = 5;
    pub const SWIM_UNDERWATER: u8 = 6;
    pub const SWIM_JUMP: u8 = 7;
    /// knocked over: on the ground or getting up from it
    pub const DOWN: u8 = 8;
    /// flying a jetpack
    pub const JETPACK: u8 = 9;
    /// falling with a parachute on, or under its canopy: `move_amount` is which of the game's animations for it
    /// its body plays (1 to 12: the fall and its turns, the opening, the canopy's float, brake and turns, the
    /// landings)
    pub const PARACHUTE: u8 = 10;
}
/// The last of `body`'s.
pub const MAX_BODY: u8 = 10;

/// `Message::Pose::action`: what a player is at because the server said so, until the server or the player ends
/// it (SA-MP's special actions).
pub mod action {
    pub const NONE: u8 = 0;
    pub const JETPACK: u8 = 1;
    pub const HANDS_UP: u8 = 2;
    pub const CUFFED: u8 = 3;
    pub const PHONE: u8 = 4;
    pub const SIT: u8 = 5;
    pub const SMOKE: u8 = 6;
    pub const DRINK_BEER: u8 = 7;
    pub const DRINK_WINE: u8 = 8;
    pub const DRINK_SPRUNK: u8 = 9;
    pub const DANCE_1: u8 = 10;
    pub const DANCE_2: u8 = 11;
    pub const DANCE_3: u8 = 12;
    pub const DANCE_4: u8 = 13;
    pub const CARRY: u8 = 14;
    pub const PISS: u8 = 15;
    pub const MAX: u8 = 15;
}
/// `Message::Pose::flags`, for its animation.
pub mod pose_flags {
    /// played again and again until the pose ends
    pub const LOOP: u8 = 1 << 0;
    /// the last frame is held until the pose ends
    pub const FREEZE: u8 = 1 << 1;
    /// the animation moves the player, as a walk does
    pub const MOVES: u8 = 1 << 2;
    /// the upper body only: the legs go on walking
    pub const UPPER_BODY: u8 = 1 << 3;
    pub const ALL: u8 = LOOP | FREEZE | MOVES | UPPER_BODY;
}
/// The most players a `Message::Far` carries.
pub const MAX_FAR: usize = 120;
/// In `PlayerState::reaction`: the player went down with it.
pub const REACTION_FALLS: u16 = 1 << 15;

/// Standing at the origin, unarmed and whole.
impl Default for PlayerState {
    fn default() -> Self {
        Self {
            position: [0.0; 3],
            velocity: [0.0; 3],
            heading: 0.0,
            move_heading: 0.0,
            flags: 0,
            move_amount: 0,
            vehicle_id: 0,
            seat: 0,
            steer: 0,
            gas: 0,
            brake: 0,
            lean: 0,
            stick: [0; 2],
            keys: 0,
            weapon: 0,
            health: FULL_HEALTH,
            armour: 0,
            fight: 0,
            strike: 0,
            aim: [0.0; 3],
            body: 0,
            pitch: 0,
            surf_vehicle: 0,
            surf_offset: [0.0; 3],
            reaction: 0,
            reaction_group: 0,
            reaction_count: 0,
        }
    }
}

/// A player's health when it's whole.
pub const FULL_HEALTH: u8 = 100;
/// A player's armour at its most.
pub const FULL_ARMOUR: u8 = 100;
/// The last of the game's commands to a fight.
pub const MAX_FIGHT_COMMAND: u8 = 19;
/// The weapons the game has, by its numbers.
pub const MAX_WEAPON: u8 = 46;
/// The most weapons a spawn gives.
pub const MAX_LOADOUT: usize = 13;

/// The game's vehicle models.
pub const VEHICLE_MODELS: std::ops::RangeInclusive<u16> = 400..=611;

impl PlayerState {
    /// on foot
    pub const WIRE_LENGTH: usize = 39;
    /// what a vehicle adds
    pub const VEHICLE_WIRE_LENGTH: usize = 4 + 1 + 3 + 4;
    /// what aiming adds
    pub const AIM_WIRE_LENGTH: usize = 12;
    /// what fighting adds
    pub const FIGHT_WIRE_LENGTH: usize = 2;
    /// what a body at something adds
    pub const BODY_WIRE_LENGTH: usize = 2;
    /// what a reaction adds
    pub const REACTION_WIRE_LENGTH: usize = 4;
    /// what standing on a vehicle adds
    pub const SURF_WIRE_LENGTH: usize = 4 + 6;

    pub fn has_surf(&self) -> bool {
        self.flags & state_flags::SURF != 0
    }

    pub fn has_body(&self) -> bool {
        self.flags & state_flags::BODY != 0
    }

    pub fn has_reaction(&self) -> bool {
        self.flags & state_flags::REACTION != 0
    }

    pub fn is_fighting(&self) -> bool {
        self.flags & state_flags::FIGHTING != 0
    }

    pub fn is_aiming(&self) -> bool {
        self.flags & state_flags::AIMING != 0
    }

    /// in a vehicle or getting into one: the vehicle fields are on the wire
    pub fn has_vehicle(&self) -> bool {
        self.flags & (state_flags::VEHICLE | state_flags::ENTERING) != 0
    }

    pub fn wire_length(&self) -> usize {
        Self::WIRE_LENGTH
            + if self.has_vehicle() {
                Self::VEHICLE_WIRE_LENGTH
            } else {
                0
            }
            + if self.is_aiming() {
                Self::AIM_WIRE_LENGTH
            } else {
                0
            }
            + if self.is_fighting() {
                Self::FIGHT_WIRE_LENGTH
            } else {
                0
            }
            + if self.has_body() {
                Self::BODY_WIRE_LENGTH
            } else {
                0
            }
            + if self.has_reaction() {
                Self::REACTION_WIRE_LENGTH
            } else {
                0
            }
            + if self.has_surf() {
                Self::SURF_WIRE_LENGTH
            } else {
                0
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
        writer.u8(self.weapon);
        writer.u8(self.health);
        writer.u8(self.armour);
        if self.is_aiming() {
            for value in self.aim.iter() {
                writer.f32(*value);
            }
        }
        if self.is_fighting() {
            writer.u8(self.fight);
            writer.u8(self.strike);
        }
        if self.has_body() {
            writer.u8(self.body);
            writer.u8(self.pitch as u8);
        }
        if self.has_reaction() {
            writer.u16(self.reaction);
            writer.u8(self.reaction_group);
            writer.u8(self.reaction_count);
        }
        if self.has_surf() {
            writer.u32(self.surf_vehicle);
            for value in self.surf_offset {
                writer.u16((value * 100.0).clamp(-32000.0, 32000.0) as i16 as u16);
            }
        }
        if self.has_vehicle() {
            writer.u32(self.vehicle_id);
            writer.u8(self.seat);
            writer.u8(self.steer as u8);
            writer.u8(self.gas);
            writer.u8(self.brake);
            writer.u8(self.lean as u8);
            writer.u8(self.stick[0] as u8);
            writer.u8(self.stick[1] as u8);
            writer.u8(self.keys);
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
        state.weapon = reader.u8()?;
        state.health = reader.u8()?;
        state.armour = reader.u8()?;
        if state.is_aiming() {
            for value in state.aim.iter_mut() {
                *value = reader.f32()?;
            }
        }
        if state.is_fighting() {
            state.fight = reader.u8()?;
            state.strike = reader.u8()?;
        }
        if state.has_body() {
            state.body = reader.u8()?;
            state.pitch = reader.u8()? as i8;
        }
        if state.has_reaction() {
            state.reaction = reader.u16()?;
            state.reaction_group = reader.u8()?;
            state.reaction_count = reader.u8()?;
        }
        if state.has_surf() {
            state.surf_vehicle = reader.u32()?;
            for value in state.surf_offset.iter_mut() {
                *value = reader.u16()? as i16 as f32 / 100.0;
            }
        }
        if state.has_vehicle() {
            state.vehicle_id = reader.u32()?;
            state.seat = reader.u8()?;
            state.steer = reader.u8()? as i8;
            state.gas = reader.u8()?;
            state.brake = reader.u8()?;
            state.lean = reader.u8()? as i8;
            state.stick = [reader.u8()? as i8, reader.u8()? as i8];
            state.keys = reader.u8()?;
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
            && self.aim.iter().all(|value| value.is_finite())
    }

    /// Whether the commands are ones a game can send: no unknown flag, a stick no further than all the way, a
    /// seat a vehicle has, and not both in a vehicle and getting into one.
    pub fn commands_are_valid(&self) -> bool {
        let both = state_flags::VEHICLE | state_flags::ENTERING;
        self.flags & !state_flags::ALL == 0
            && self.keys & !drive_keys::ALL == 0
            && self.move_amount <= MOVE_AMOUNT_FULL
            && self.flags & both != both
            && (self.flags & state_flags::LEAVING == 0 || self.flags & state_flags::VEHICLE != 0)
            && (self.flags & state_flags::FIRING == 0
                || self.is_aiming()
                || self.flags & state_flags::VEHICLE != 0)
            && (self.flags & (state_flags::LOOK_LEFT | state_flags::LOOK_RIGHT) == 0
                || self.flags & state_flags::VEHICLE != 0)
            && self.weapon <= MAX_WEAPON
            && self.health <= FULL_HEALTH
            && self.armour <= FULL_ARMOUR
            && self.fight <= MAX_FIGHT_COMMAND
            && (!self.has_body() || (1..=MAX_BODY).contains(&self.body))
            && (self.flags & state_flags::BODY == 0 || self.flags & state_flags::VEHICLE == 0)
            && (self.flags & state_flags::SURF == 0 || self.flags & state_flags::VEHICLE == 0)
            && (!self.has_vehicle() || (self.seat < MAX_SEATS && self.vehicle_id != 0))
    }
}

/// Where a vehicle is and how it moves, as the game that simulates it has it.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct VehicleState {
    pub position: [f32; 3],
    /// a unit quaternion (x, y, z, w)
    pub rotation: [f32; 4],
    pub velocity: [f32; 3],
    /// radians a second about the world's axes
    pub turn_speed: [f32; 3],
    /// The state of its parts, as the game's damage manager packs them. Seven panels (the wings, the windscreen,
    /// the bumpers), 4 bits each; an aeroplane's parts are in there too, 2 bits each.
    pub panels: u32,
    /// six doors (bonnet, boot, four doors), 3 bits each: 0 whole to 4 missing
    pub doors: u32,
    /// What it has left before it burns and blows up, 1000 when new: not what it looks like, which is the parts'.
    pub health: u16,
    /// the engine's own state, 0 to 250: what it smokes
    pub engine: u8,
    /// four wheels (a bike's two), 2 bits each: 0 whole, 1 burst, 2 missing
    pub wheels: u8,
    /// four lights, 2 bits each: 0 whole, 1 smashed
    pub lights: u8,
    /// `vehicle_flags`
    pub flags: u8,
    /// its four colours, as the game numbers a car's colours
    pub colours: [u8; 4],
    /// how far its six doors (bonnet, boot, four doors) stand open, 2 bits each: 0 shut to 3 wide open
    pub open: u16,
    /// Its moving parts, as its own game has them. How fast its rotor or its propeller turns, 0 to 255.
    pub spin: u8,
    /// an aeroplane's landing gear: 0 down, 127 up, between them on its way up, below 0 on its way down
    pub gear: i8,
    /// its moving part, as the game counts it: a tow truck's arm, a tipper's bed, a jet's nozzles
    pub part: u16,
    /// its turret's turn and lift, in 10000ths of a radian
    pub gun: [i16; 2],
    /// the vehicle it tows, 0 for none
    pub tow: u32,
}

pub mod vehicle_flags {
    /// blown up: a wreck from now on
    pub const WRECKED: u8 = 1 << 0;
    /// its engine runs
    pub const ENGINE: u8 = 1 << 1;
    /// its lights are on
    pub const LIGHTS: u8 = 1 << 2;
    /// its horn sounds
    pub const HORN: u8 = 1 << 3;
    /// its siren is on
    pub const SIREN: u8 = 1 << 4;
    /// it's fitted with hydraulics
    pub const HYDRAULICS: u8 = 1 << 5;
    /// its nitro burns
    pub const NITRO: u8 = 1 << 6;
    /// it is in water, as its own game has it
    pub const IN_WATER: u8 = 1 << 7;
    pub const ALL: u8 = WRECKED | ENGINE | LIGHTS | HORN | SIREN | HYDRAULICS | NITRO | IN_WATER;
}

/// the most a vehicle's health is believed to be: a script can make one stronger than new
pub const MAX_VEHICLE_HEALTH: u16 = 10000;

impl VehicleState {
    pub const WIRE_LENGTH: usize = 13 * 4 + 4 + 4 + 2 + 4 + 4 + 2 + 12;

    fn fields(&self) -> impl Iterator<Item = &f32> {
        self.position
            .iter()
            .chain(self.rotation.iter())
            .chain(self.velocity.iter())
            .chain(self.turn_speed.iter())
    }

    pub fn write(&self, writer: &mut Writer) {
        for value in self.fields() {
            writer.f32(*value);
        }
        writer.u32(self.panels);
        writer.u32(self.doors);
        writer.u16(self.health);
        writer.u8(self.engine);
        writer.u8(self.wheels);
        writer.u8(self.lights);
        writer.u8(self.flags);
        for colour in self.colours {
            writer.u8(colour);
        }
        writer.u16(self.open);
        writer.u8(self.spin);
        writer.u8(self.gear as u8);
        writer.u16(self.part);
        writer.u16(self.gun[0] as u16);
        writer.u16(self.gun[1] as u16);
        writer.u32(self.tow);
    }

    pub fn read(reader: &mut Reader) -> WireResult<Self> {
        let mut state = VehicleState::default();
        for value in state
            .position
            .iter_mut()
            .chain(state.rotation.iter_mut())
            .chain(state.velocity.iter_mut())
            .chain(state.turn_speed.iter_mut())
        {
            *value = reader.f32()?;
        }
        state.panels = reader.u32()?;
        state.doors = reader.u32()?;
        state.health = reader.u16()?;
        state.engine = reader.u8()?;
        state.wheels = reader.u8()?;
        state.lights = reader.u8()?;
        state.flags = reader.u8()?;
        for colour in state.colours.iter_mut() {
            *colour = reader.u8()?;
        }
        state.open = reader.u16()?;
        state.spin = reader.u8()?;
        state.gear = reader.u8()? as i8;
        state.part = reader.u16()?;
        state.gun = [reader.u16()? as i16, reader.u16()? as i16];
        state.tow = reader.u32()?;
        Ok(state)
    }

    /// Whether a game can send it: numbers that are numbers, an orientation that is one, and parts in states the
    /// game has.
    pub fn is_valid(&self) -> bool {
        let length: f32 = self.rotation.iter().map(|value| value * value).sum();
        let parts = |packed: u32, count: u32, bits: u32, most: u32| {
            packed >> (count * bits) == 0
                && (0..count).all(|part| (packed >> (part * bits)) & ((1 << bits) - 1) <= most)
        };
        self.fields().all(|value| value.is_finite())
            && (0.9..=1.1).contains(&length)
            && self.panels >> 28 == 0
            && parts(self.doors, 6, 3, 4)
            && parts(self.wheels as u32, 4, 2, 2)
            && parts(self.lights as u32, 4, 2, 1)
            && self.health <= MAX_VEHICLE_HEALTH
            && self.engine <= 250
            && self.flags & !vehicle_flags::ALL == 0
            && self.open >> 12 == 0
            && self.gear != i8::MIN
    }
}

/// One vehicle in a snapshot: which, the server's time when it received the sample, what it is, the player whose
/// game simulates it (0 for nobody's) and the sample.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct VehicleEntry {
    pub vehicle_id: u32,
    pub time_ms: u32,
    pub model: u16,
    pub owner: u16,
    pub state: VehicleState,
}

impl VehicleEntry {
    pub const WIRE_LENGTH: usize = 4 + 4 + 2 + 2 + VehicleState::WIRE_LENGTH;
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
/// A player's line of the scores.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct ScoreRow {
    pub player_id: u16,
    pub kills: u16,
    pub deaths: u16,
    /// the round trip to its game, in milliseconds
    pub ping_ms: u16,
}

/// the most rows in one `Scores`
pub const MAX_SCORE_ROWS: usize = 50;

/// Whether the game has a ped of that model (data/peds.ide): what a player can look like.
pub fn is_ped_model(model: u16) -> bool {
    const RANGES: [(u16, u16); 12] = [
        (0, 0),
        (7, 7),
        (9, 41),
        (43, 64),
        (66, 73),
        (75, 85),
        (87, 118),
        (120, 148),
        (150, 207),
        (209, 264),
        (274, 288),
        (290, 299),
    ];
    RANGES
        .iter()
        .any(|&(first, last)| model >= first && model <= last)
}

#[derive(Clone, Debug, PartialEq)]
pub enum Message {
    // the Stream lane: newest wins, never sent again
    /// client to server: the client's own player
    State(PlayerState),
    /// server to client: the players the server chose to send this tick
    Snapshot(Vec<SnapshotEntry>),
    /// client to server: the vehicles the client's game simulates, by the server's ids
    Vehicles(Vec<(u32, VehicleState)>),
    /// server to client: the vehicles the server chose to send this tick, none of them the client's own
    VehicleSnapshot(Vec<VehicleEntry>),

    // the Event lane: arrives, in order
    /// server to client, first: who the client is
    Welcome { player_id: u16, tick_rate: u8 },
    /// server to client: a player is on the server
    Joined {
        player_id: u16,
        name: String,
        /// what it looks like: a ped's model, as the game numbers them (0 is the story's own player)
        skin: u16,
    },
    /// server to client: a player has gone
    Left { player_id: u16 },
    /// client to server: a vehicle of the client's game that the server doesn't know, to be made one of the
    /// world's. `token` is the client's own name for it, given back in the answer.
    VehicleRegister {
        token: u32,
        model: u16,
        state: VehicleState,
    },
    /// server to client: the vehicle registered as `token` is `vehicle_id`, and the client's to simulate
    VehicleRegistered { token: u32, vehicle_id: u32 },
    /// server to client: who simulates the vehicle from now on, sent to the one that did and the one that does
    VehicleOwner { vehicle_id: u32, owner: u16 },
    /// client to server: the client's game no longer has the vehicle it simulated. Server to client: the vehicle
    /// is no longer one of the world's.
    VehicleGone { vehicle_id: u32 },
    /// server to client: the seat the client's player took or asked for isn't its: it gets out
    SeatRefused { vehicle_id: u32 },
    /// client to server: a bullet of the client's player hit `target` in its game. The server decides what that
    /// does.
    /// `part` is where on its body, as the game numbers a ped's parts (`PART_HEAD`); 0 when it isn't known.
    Hit { target: u16, weapon: u8, part: u8 },
    /// A bullet or a blast on a vehicle. Client to server (`player_id` and `damage` 0): the client's player's hit
    /// a vehicle another game simulates, at `place` in the world, on `part` as the game numbers a vehicle's (a
    /// wheel bursts). Server to the vehicle's owner: `player_id`'s did, and takes `damage` from it.
    VehicleHit {
        vehicle_id: u32,
        player_id: u16,
        weapon: u8,
        part: u8,
        damage: u16,
        place: [f32; 3],
    },
    /// Two players' vehicles crashed, and one game says what the crash did to the other's. Client to server: in
    /// the client's game its vehicle `by` hit `vehicle_id`, which another game simulates, and changed that one's
    /// speed by `push` (metres a second) and its turn by `spin` (radians a second), at `time` on the server's
    /// clock. A crash is said in two parts: its first blow (`part` 0) at once, so; and how the crash left that
    /// vehicle (`part` 1): at `time` it was at `place`, turned as `rotation` (a unit quaternion), moving at `push`
    /// and turning at `spin`. Server to the vehicle's owner, once it has checked it: that game takes the first
    /// in place of the blow it worked out itself, and puts its vehicle where the second has it.
    VehicleCrash {
        vehicle_id: u32,
        by: u32,
        time: u32,
        part: u8,
        place: [f32; 3],
        rotation: [f32; 4],
        push: [f32; 3],
        spin: [f32; 3],
    },
    /// A vehicle's doors. Client to server: the driver asks for its vehicle to be locked, or not. Server to
    /// client: the vehicle is locked for this player (nobody gets into it, by a door or by force, but the player
    /// that locked it), or no longer.
    VehicleLock { vehicle_id: u32, locked: bool },
    /// client to server: what is hurting the client's player in its own game (fire, gas) is `by`'s, with that
    /// weapon. If it dies of it, the server says who killed it.
    Hurt { by: u16, weapon: u8 },
    /// A line of chat. Client → server with `player_id` 0; server → everybody with who said it, cleaned.
    Chat { player_id: u16, text: String },
    /// What a player looks like (`Joined::skin`). Client → server with `player_id` 0: the client asks for it;
    /// server → everybody: `player_id` has it from now.
    Skin { player_id: u16, skin: u16 },
    /// server to client: the world's clock (the game's hour and minute, which then runs a minute a second) and
    /// its weather, as the game numbers them. When the client joins, when the weather changes, and now and then.
    World { hour: u8, minute: u8, weather: u8 },
    /// What a player is at beyond what its game plays by itself: one of `action`'s, and an animation of the game's
    /// by its file's and its own names (none: no animation), with `pose_flags`. Server to client: `player_id` is
    /// at that now (the client's own player too); it takes the place of what it was at. Client to server: the
    /// client's player ended its own (`action` NONE, no animation): nothing else is a client's to ask.
    Pose {
        player_id: u16,
        action: u8,
        flags: u8,
        library: String,
        name: String,
    },
    /// A knife from behind. Client to server: the client's player does it to `victim` (`killer` 0). Server to
    /// client: `killer` does it to `victim`, and both are played; the death follows.
    Stealth { killer: u16, victim: u16 },
    /// server to client: where some players are on the map (the game's units, whole), a few at a time, for those
    /// too far to be shown
    Far { players: Vec<(u16, i16, i16)> },
    /// server to client: `player_id` (0: every player) is no longer where this client can see it (it is in another
    /// world): what was last heard of it is forgotten, until it is heard of again.
    Hidden { player_id: u16 },
    /// server to client: the client's player is given a vehicle of that model there, at its wheel, in place of the
    /// one it was last given so; its game makes it and registers it as any vehicle. `model` 0: the one it was
    /// given is taken away, and the player is on foot.
    Mount {
        model: u16,
        position: [f32; 3],
        heading: f32,
        /// its two colours, as the game numbers a car's colours
        colours: [u8; 2],
    },
    /// server to client: the client's player, and the vehicle it drives, is held where it is (`on`), or let go,
    /// from `at` on the server's clock (0: now): every game lets go at the same moment, whatever its ping.
    Hold { on: bool, at: u32 },
    /// server to client: a mark of the world's for this client alone, by a number of the server's (`mark`'s
    /// kinds; NONE takes it away): a checkpoint that points `toward` the next, or the last one, `size` across.
    Mark {
        id: u8,
        kind: u8,
        position: [f32; 3],
        toward: [f32; 3],
        size: f32,
    },
    /// server to client: a part of one of the gamemode's display scripts (JavaScript, run by the game in a sandbox
    /// that can draw and read, and change nothing): `parts` of them make the script, which then takes the place of
    /// the one of the same name. `parts` 0: every script is forgotten (the gamemode started again).
    Script {
        name: String,
        part: u16,
        parts: u16,
        bytes: Vec<u8>,
    },
    /// server to client: something the gamemode tells its display scripts, by name, with what it says (JSON).
    Tell { name: String, data: Vec<u8> },
    /// server to client: whether the client's game makes its own people on foot (`peds`) and its own traffic and
    /// parked cars (`vehicles`). Those it has go when it no longer makes them.
    Population { peds: bool, vehicles: bool },
    /// server to client: a part of a ghost, for this client alone: a vehicle of that `model` that nothing touches,
    /// shown where a recorded drive was (`GHOST_FRAME` bytes a frame: its time in ms, its place, its rotation),
    /// the recording's time 0 being `start_at` on the server's clock. By a number of the gamemode's; `parts` 0
    /// takes it away.
    Ghost {
        id: u8,
        model: u16,
        start_at: u32,
        part: u16,
        parts: u16,
        bytes: Vec<u8>,
    },
    /// server to client: what the client's player can't do for now (`controls`' bits): its game doesn't take the
    /// key. A game that does it anyway is the gamemode's to see (the player's state says where it is).
    Controls { off: u8 },
    /// server to client: what `player_id` (the client's own too) goes through (`collisions`' bits). Two players'
    /// bodies, or vehicles, go through each other when either has the bit: every game is told of every player, so
    /// that all of them have the two the same way.
    Collisions { player_id: u16, off: u8 },
    /// server to client: somebody of the gamemode's that stands there for this client alone, by a number of the
    /// gamemode's: a ped of that `model` that doesn't move, isn't hurt and isn't synchronised (`actor`'s bits).
    /// `model` 0 takes it away.
    Actor {
        id: u8,
        model: u16,
        position: [f32; 3],
        heading: f32,
        flags: u8,
    },
    /// server to client: how vehicles handle in this client's game: those of `model`, or (0) the one its player
    /// drives, whatever its model. `fields` are what differs from the game's own handling of the model
    /// (`handling`'s numbers, each with its value's 32 bits: a float's, a whole number's, a letter's); none gives
    /// the game's own back.
    Handling { model: u16, fields: Vec<(u8, u32)> },
    /// server to client: where this client's game looks from (`camera`'s modes). `ms` is how long it takes to get
    /// there from where it looks now (0: at once), `fov` its angle in degrees (0: the game's own).
    Camera {
        mode: u8,
        position: [f32; 3],
        look_at: [f32; 3],
        target: u16,
        fov: f32,
        ms: u16,
    },
    /// server to client: this client's screen goes to a colour (`out`) or comes back from it, in `ms`.
    CameraFade { out: bool, ms: u16, colour: [u8; 3] },
    /// client to server: something one of the gamemode's display scripts says to the gamemode, by name, with what
    /// it says (JSON). A player's word, never a fact: the gamemode checks it as it checks a command.
    Signal { name: String, data: Vec<u8> },
    /// client to server: the client wants the scores
    ScoresAsk,
    /// server to client: how many players are on, and the first of them by kills, the client's own among them
    Scores { total: u16, rows: Vec<ScoreRow> },
    /// server to client: the client's player is put there, whole or as hurt as `health` says, with those weapons
    /// (the game's number and the ammunition) and no others. When it joins, and after it died. `placed` is false
    /// when the server has no place of its own for it: the position is the player's own, as the server last knew
    /// it, and the player stays where it is.
    Spawn {
        placed: bool,
        position: [f32; 3],
        heading: f32,
        health: u8,
        armour: u8,
        weapons: Vec<(u8, u16)>,
    },
    /// server to client: the client's player's health and armour are now these, by `by`'s `weapon` (0 for
    /// nobody's)
    Health {
        health: u8,
        armour: u8,
        by: u16,
        weapon: u8,
        /// where on its body it was hit, as the hit said (0 when it wasn't a hit on a part)
        part: u8,
    },
    /// Something thrown or launched: a grenade, a rocket. Client to server: the client's player did, in its
    /// game (`player_id` 0); server to client: `player_id` did, and the client's game makes the same thing
    /// there, moving so. `velocity` is a second's. With the detonator as `weapon` nothing is made: that
    /// player's charges go off.
    Projectile {
        player_id: u16,
        weapon: u8,
        position: [f32; 3],
        velocity: [f32; 3],
    },
    /// What a player threw went off, there: its own game says where, and the others', which have the same thing
    /// moving by their own physics, set theirs off at that place. Client to server (`player_id` 0), and on to
    /// the games nearby.
    Blast {
        player_id: u16,
        weapon: u8,
        position: [f32; 3],
    },
    /// server to client: a player died, by `killer`'s `weapon` (0 for nobody's)
    Death {
        player_id: u16,
        killer: u16,
        weapon: u8,
    },
}

const TYPE_STATE: u8 = 1;
const TYPE_SNAPSHOT: u8 = 2;
const TYPE_VEHICLES: u8 = 3;
const TYPE_VEHICLE_SNAPSHOT: u8 = 4;
/// types from here up are reliable
const FIRST_RELIABLE_TYPE: u8 = 16;
const TYPE_WELCOME: u8 = 16;
const TYPE_JOINED: u8 = 17;
const TYPE_LEFT: u8 = 18;
const TYPE_VEHICLE_REGISTER: u8 = 19;
const TYPE_VEHICLE_REGISTERED: u8 = 20;
const TYPE_VEHICLE_OWNER: u8 = 21;
const TYPE_VEHICLE_GONE: u8 = 22;
const TYPE_SEAT_REFUSED: u8 = 23;
const TYPE_HIT: u8 = 24;
const TYPE_SPAWN: u8 = 25;
const TYPE_HEALTH: u8 = 26;
const TYPE_DEATH: u8 = 27;
const TYPE_PROJECTILE: u8 = 28;
const TYPE_BLAST: u8 = 29;
const TYPE_VEHICLE_HIT: u8 = 30;
const TYPE_HURT: u8 = 31;
const TYPE_CHAT: u8 = 32;
const TYPE_SKIN: u8 = 33;
const TYPE_SCORES_ASK: u8 = 34;
const TYPE_SCORES: u8 = 35;
const TYPE_WORLD: u8 = 36;
const TYPE_POSE: u8 = 37;
const TYPE_STEALTH: u8 = 38;
const TYPE_FAR: u8 = 39;
const TYPE_HIDDEN: u8 = 40;
const TYPE_MOUNT: u8 = 41;
const TYPE_HOLD: u8 = 42;
const TYPE_MARK: u8 = 43;
const TYPE_SCRIPT: u8 = 44;
const TYPE_TELL: u8 = 45;
const TYPE_POPULATION: u8 = 46;
const TYPE_SIGNAL: u8 = 47;
const TYPE_VEHICLE_CRASH: u8 = 48;
const TYPE_VEHICLE_LOCK: u8 = 49;
// 50 to 59 are the vehicles' branch's to take
const TYPE_CONTROLS: u8 = 60;
const TYPE_GHOST: u8 = 61;
const TYPE_COLLISIONS: u8 = 62;
const TYPE_ACTOR: u8 = 63;
const TYPE_HANDLING: u8 = 64;
const TYPE_CAMERA: u8 = 65;
const TYPE_CAMERA_FADE: u8 = 66;

/// A frame of a recorded drive: u32 time (ms), 3 f32 place, 4 i16 rotation (a unit quaternion's x, y, z, w by
/// 32767), little-endian.
pub const GHOST_FRAME: usize = 24;
/// The most frames a recording holds: a quarter of an hour at twenty a second.
pub const MAX_GHOST_FRAMES: usize = 18_000;

/// `Message::Controls::off`: what a player can't do.
pub mod controls {
    /// get out of the vehicle it is in
    pub const EXIT_VEHICLE: u8 = 1;
    /// get into a vehicle
    pub const ENTER_VEHICLE: u8 = 2;
    /// fire, hit, throw, from a vehicle too: the server refuses its hits as well
    pub const FIRE: u8 = 4;
    /// aim a weapon
    pub const AIM: u8 = 8;
    /// take another weapon in hand
    pub const SWITCH_WEAPON: u8 = 16;
    pub const ALL: u8 = 31;
}

/// `Message::Collisions::off`: what a player goes through.
pub mod collisions {
    /// the other players on foot, when it is on foot too
    pub const PLAYERS: u8 = 1;
    /// the other players' vehicles, and they its own; on foot, the other players' vehicles as well
    pub const VEHICLES: u8 = 2;
    pub const ALL: u8 = 3;
}

/// `Message::Camera::mode`.
pub mod camera {
    /// the game's own camera again, behind the player
    pub const OWN: u8 = 0;
    /// at `position`, looking at `look_at`
    pub const FIXED: u8 = 1;
    /// at `position`, turning to keep the player `target` in sight
    pub const WATCH: u8 = 2;
    /// behind the player `target`, as the game follows its own player
    pub const FOLLOW: u8 = 3;
    /// shakes where it is, `fov` being how hard
    pub const SHAKE: u8 = 4;
    pub const MAX: u8 = 4;
}

/// What `Message::Handling::fields` name: every number of the game's handling.cfg, by the names of its columns.
/// The first group is every vehicle's; `bike.`, `flying.` and `boat.` are those vehicles' own lines.
pub mod handling {
    #[derive(Clone, Copy, PartialEq, Eq, Debug)]
    pub enum Kind {
        /// a number
        Float,
        /// a whole number
        Whole,
        /// a letter
        Letter,
    }
    /// The most fields in one message: all of them, set and scaled.
    pub const MAX_FIELDS: usize = 192;
    /// Added to a float field's number: the value multiplies what the vehicle has, where a bare number replaces it.
    pub const SCALE: u8 = 0x80;
    pub const FIELDS: &[(u8, &str, Kind)] = &[
        (0, "mass", Kind::Float),
        (1, "turnMass", Kind::Float),
        (2, "dragCoeff", Kind::Float),
        (3, "centerOfMassX", Kind::Float),
        (4, "centerOfMassY", Kind::Float),
        (5, "centerOfMassZ", Kind::Float),
        (6, "percentSubmerged", Kind::Whole),
        (7, "tractionMultiplier", Kind::Float),
        (8, "tractionLoss", Kind::Float),
        (9, "tractionBias", Kind::Float),
        (10, "numberOfGears", Kind::Whole),
        (11, "maxVelocity", Kind::Float),
        (12, "engineAcceleration", Kind::Float),
        (13, "engineInertia", Kind::Float),
        (14, "driveType", Kind::Letter),
        (15, "engineType", Kind::Letter),
        (16, "brakeDeceleration", Kind::Float),
        (17, "brakeBias", Kind::Float),
        (18, "abs", Kind::Whole),
        (19, "steeringLock", Kind::Float),
        (20, "suspensionForceLevel", Kind::Float),
        (21, "suspensionDamping", Kind::Float),
        (22, "suspensionHighSpeedDamping", Kind::Float),
        (23, "suspensionUpperLimit", Kind::Float),
        (24, "suspensionLowerLimit", Kind::Float),
        (25, "suspensionFrontRearBias", Kind::Float),
        (26, "suspensionAntiDiveMultiplier", Kind::Float),
        (27, "seatOffsetDistance", Kind::Float),
        (28, "collisionDamageMultiplier", Kind::Float),
        (29, "monetary", Kind::Whole),
        (30, "modelFlags", Kind::Whole),
        (31, "handlingFlags", Kind::Whole),
        (32, "headLight", Kind::Whole),
        (33, "tailLight", Kind::Whole),
        (34, "animGroup", Kind::Whole),
        (40, "bike.leanForwardCOM", Kind::Float),
        (41, "bike.leanForwardForce", Kind::Float),
        (42, "bike.leanBackCOM", Kind::Float),
        (43, "bike.leanBackForce", Kind::Float),
        (44, "bike.maxLean", Kind::Float),
        (45, "bike.fullAnimLean", Kind::Float),
        (46, "bike.desLean", Kind::Float),
        (47, "bike.speedSteer", Kind::Float),
        (48, "bike.slipSteer", Kind::Float),
        (49, "bike.noPlayerCOMz", Kind::Float),
        (50, "bike.wheelieAngle", Kind::Float),
        (51, "bike.stoppieAngle", Kind::Float),
        (52, "bike.wheelieSteer", Kind::Float),
        (53, "bike.wheelieStabMult", Kind::Float),
        (54, "bike.stoppieStabMult", Kind::Float),
        (60, "flying.thrust", Kind::Float),
        (61, "flying.thrustFallOff", Kind::Float),
        (62, "flying.yaw", Kind::Float),
        (63, "flying.yawStab", Kind::Float),
        (64, "flying.sideSlip", Kind::Float),
        (65, "flying.roll", Kind::Float),
        (66, "flying.rollStab", Kind::Float),
        (67, "flying.pitch", Kind::Float),
        (68, "flying.pitchStab", Kind::Float),
        (69, "flying.formLift", Kind::Float),
        (70, "flying.attackLift", Kind::Float),
        (71, "flying.gearUpResistance", Kind::Float),
        (72, "flying.gearDownLift", Kind::Float),
        (73, "flying.wind", Kind::Float),
        (74, "flying.moveResistance", Kind::Float),
        (75, "flying.turnResistanceX", Kind::Float),
        (76, "flying.turnResistanceY", Kind::Float),
        (77, "flying.turnResistanceZ", Kind::Float),
        (78, "flying.speedResistanceX", Kind::Float),
        (79, "flying.speedResistanceY", Kind::Float),
        (80, "flying.speedResistanceZ", Kind::Float),
        (90, "boat.thrustY", Kind::Float),
        (91, "boat.thrustZ", Kind::Float),
        (92, "boat.thrustAppZ", Kind::Float),
        (93, "boat.aquaplaneForce", Kind::Float),
        (94, "boat.aquaplaneLimit", Kind::Float),
        (95, "boat.aquaplaneOffset", Kind::Float),
        (96, "boat.waveAudioMult", Kind::Float),
        (97, "boat.lookBehindCamHeight", Kind::Float),
        (98, "boat.moveResistanceX", Kind::Float),
        (99, "boat.moveResistanceY", Kind::Float),
        (100, "boat.moveResistanceZ", Kind::Float),
        (101, "boat.turnResistanceX", Kind::Float),
        (102, "boat.turnResistanceY", Kind::Float),
        (103, "boat.turnResistanceZ", Kind::Float),
    ];

    /// A field's kind, by its number.
    pub fn kind(id: u8) -> Option<Kind> {
        FIELDS
            .iter()
            .find(|field| field.0 == id)
            .map(|field| field.2)
    }

    /// Whether a game can take that value for that field: a number that is one, and for the few a game divides
    /// by or counts with, one it can.
    pub fn valid(id: u8, bits: u32) -> bool {
        let float = f32::from_bits(bits);
        if id & SCALE != 0 {
            return kind(id & !SCALE) == Some(Kind::Float)
                && float.is_finite()
                && (0.01..=100.0).contains(&float);
        }
        let Some(kind) = kind(id) else { return false };
        match (id, kind) {
            // mass, turn mass: divided by
            (0 | 1, _) => float.is_finite() && (1.0..=1.0e6).contains(&float),
            (6, _) => (1..=200).contains(&bits),
            (10, _) => (1..=5).contains(&bits),
            (11, _) => float.is_finite() && (0.1..=1.0e4).contains(&float),
            (14, _) => [b'F', b'R', b'4'].contains(&(bits as u8)) && bits < 256,
            (15, _) => [b'P', b'D', b'E'].contains(&(bits as u8)) && bits < 256,
            (18, _) => bits <= 1,
            // the suspension's force: divided by
            (20, _) => float.is_finite() && (0.01..=1.0e3).contains(&float),
            (32 | 33 | 34, _) => bits < 256,
            (_, Kind::Float) => float.is_finite() && float.abs() <= 1.0e6,
            (_, Kind::Whole) => true,
            (_, Kind::Letter) => bits < 128,
        }
    }
}

/// `Message::Actor::flags`.
pub mod actor {
    /// the players bump into it; without, they go through
    pub const SOLID: u8 = 1;
    pub const ALL: u8 = 1;
}

/// The most bytes of a script in one `Message::Script`, and of what a `Message::Tell` says.
pub const MAX_SCRIPT_PART: usize = 1000;
/// The most parts a script is made of: 1 MB.
pub const MAX_SCRIPT_PARTS: u16 = 1000;

/// `Message::Mark::kind`.
pub mod mark {
    pub const NONE: u8 = 0;
    /// a checkpoint with an arrow to the next
    pub const CHECKPOINT: u8 = 1;
    /// the last checkpoint
    pub const FINISH: u8 = 2;
    pub const MAX: u8 = 2;
}

/// the game's weathers are numbered 0 to this
pub const MAX_WEATHER: u8 = 22;

/// `Message::Hit::part` for the head.
pub const PART_HEAD: u8 = 9;

/// type and length
pub const MESSAGE_HEADER_LENGTH: usize = 3;
pub const SNAPSHOT_HEADER_LENGTH: usize = MESSAGE_HEADER_LENGTH + 1;
pub const MAX_SNAPSHOT_ENTRIES: usize = 255;
/// the most vehicles in one `Vehicles` or `VehicleSnapshot`: what fits a datagram with room to spare
pub const MAX_VEHICLE_ENTRIES: usize = 12;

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
            Message::Vehicles(_) => TYPE_VEHICLES,
            Message::VehicleSnapshot(_) => TYPE_VEHICLE_SNAPSHOT,
            Message::VehicleRegister { .. } => TYPE_VEHICLE_REGISTER,
            Message::VehicleRegistered { .. } => TYPE_VEHICLE_REGISTERED,
            Message::VehicleOwner { .. } => TYPE_VEHICLE_OWNER,
            Message::VehicleGone { .. } => TYPE_VEHICLE_GONE,
            Message::SeatRefused { .. } => TYPE_SEAT_REFUSED,
            Message::Hit { .. } => TYPE_HIT,
            Message::Spawn { .. } => TYPE_SPAWN,
            Message::Health { .. } => TYPE_HEALTH,
            Message::Death { .. } => TYPE_DEATH,
            Message::Projectile { .. } => TYPE_PROJECTILE,
            Message::Blast { .. } => TYPE_BLAST,
            Message::VehicleHit { .. } => TYPE_VEHICLE_HIT,
            Message::VehicleCrash { .. } => TYPE_VEHICLE_CRASH,
            Message::VehicleLock { .. } => TYPE_VEHICLE_LOCK,
            Message::Hurt { .. } => TYPE_HURT,
            Message::Chat { .. } => TYPE_CHAT,
            Message::Skin { .. } => TYPE_SKIN,
            Message::ScoresAsk => TYPE_SCORES_ASK,
            Message::World { .. } => TYPE_WORLD,
            Message::Pose { .. } => TYPE_POSE,
            Message::Stealth { .. } => TYPE_STEALTH,
            Message::Far { .. } => TYPE_FAR,
            Message::Hidden { .. } => TYPE_HIDDEN,
            Message::Mount { .. } => TYPE_MOUNT,
            Message::Hold { .. } => TYPE_HOLD,
            Message::Mark { .. } => TYPE_MARK,
            Message::Script { .. } => TYPE_SCRIPT,
            Message::Tell { .. } => TYPE_TELL,
            Message::Population { .. } => TYPE_POPULATION,
            Message::Signal { .. } => TYPE_SIGNAL,
            Message::Controls { .. } => TYPE_CONTROLS,
            Message::Ghost { .. } => TYPE_GHOST,
            Message::Collisions { .. } => TYPE_COLLISIONS,
            Message::Actor { .. } => TYPE_ACTOR,
            Message::Handling { .. } => TYPE_HANDLING,
            Message::Camera { .. } => TYPE_CAMERA,
            Message::CameraFade { .. } => TYPE_CAMERA_FADE,
            Message::Scores { .. } => TYPE_SCORES,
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
            Message::Joined {
                player_id,
                name,
                skin,
            } => {
                writer.u16(*player_id);
                writer.short_string(name);
                writer.u16(*skin);
            }
            Message::Left { player_id } => writer.u16(*player_id),
            Message::Vehicles(vehicles) => {
                let count = vehicles.len().min(MAX_VEHICLE_ENTRIES);
                writer.u8(count as u8);
                for (vehicle_id, state) in &vehicles[..count] {
                    writer.u32(*vehicle_id);
                    state.write(&mut writer);
                }
            }
            Message::VehicleSnapshot(entries) => {
                let count = entries.len().min(MAX_VEHICLE_ENTRIES);
                writer.u8(count as u8);
                for entry in &entries[..count] {
                    writer.u32(entry.vehicle_id);
                    writer.u32(entry.time_ms);
                    writer.u16(entry.model);
                    writer.u16(entry.owner);
                    entry.state.write(&mut writer);
                }
            }
            Message::VehicleRegister {
                token,
                model,
                state,
            } => {
                writer.u32(*token);
                writer.u16(*model);
                state.write(&mut writer);
            }
            Message::VehicleRegistered { token, vehicle_id } => {
                writer.u32(*token);
                writer.u32(*vehicle_id);
            }
            Message::VehicleOwner { vehicle_id, owner } => {
                writer.u32(*vehicle_id);
                writer.u16(*owner);
            }
            Message::VehicleGone { vehicle_id } | Message::SeatRefused { vehicle_id } => {
                writer.u32(*vehicle_id)
            }
            Message::VehicleLock { vehicle_id, locked } => {
                writer.u32(*vehicle_id);
                writer.u8(*locked as u8);
            }
            Message::Hit {
                target,
                weapon,
                part,
            } => {
                writer.u16(*target);
                writer.u8(*weapon);
                writer.u8(*part);
            }
            Message::VehicleHit {
                vehicle_id,
                player_id,
                weapon,
                part,
                damage,
                place,
            } => {
                writer.u32(*vehicle_id);
                writer.u16(*player_id);
                writer.u8(*weapon);
                writer.u8(*part);
                writer.u16(*damage);
                for value in place.iter() {
                    writer.f32(*value);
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
                writer.u32(*vehicle_id);
                writer.u32(*by);
                writer.u32(*time);
                writer.u8(*part);
                for value in place
                    .iter()
                    .chain(rotation.iter())
                    .chain(push.iter())
                    .chain(spin.iter())
                {
                    writer.f32(*value);
                }
            }
            Message::Hurt { by, weapon } => {
                writer.u16(*by);
                writer.u8(*weapon);
            }
            Message::Chat { player_id, text } => {
                writer.u16(*player_id);
                writer.short_string(text);
            }
            Message::Skin { player_id, skin } => {
                writer.u16(*player_id);
                writer.u16(*skin);
            }
            Message::ScoresAsk => {}
            Message::Pose {
                player_id,
                action,
                flags,
                library,
                name,
            } => {
                writer.u16(*player_id);
                writer.u8(*action);
                writer.u8(*flags);
                writer.short_string(library);
                writer.short_string(name);
            }
            Message::Stealth { killer, victim } => {
                writer.u16(*killer);
                writer.u16(*victim);
            }
            Message::Script {
                name,
                part,
                parts,
                bytes,
            } => {
                writer.short_string(name);
                writer.u16(*part);
                writer.u16(*parts);
                let bytes = &bytes[..bytes.len().min(MAX_SCRIPT_PART)];
                writer.u16(bytes.len() as u16);
                writer.bytes(bytes);
            }
            Message::Tell { name, data } | Message::Signal { name, data } => {
                writer.short_string(name);
                let data = &data[..data.len().min(MAX_SCRIPT_PART)];
                writer.u16(data.len() as u16);
                writer.bytes(data);
            }
            Message::Hidden { player_id } => writer.u16(*player_id),
            Message::Mount {
                model,
                position,
                heading,
                colours,
            } => {
                writer.u16(*model);
                for value in position {
                    writer.f32(*value);
                }
                writer.f32(*heading);
                writer.u8(colours[0]);
                writer.u8(colours[1]);
            }
            Message::Hold { on, at } => {
                writer.u8(*on as u8);
                writer.u32(*at);
            }
            Message::Controls { off } => writer.u8(*off),
            Message::Collisions { player_id, off } => {
                writer.u16(*player_id);
                writer.u8(*off);
            }
            Message::Handling { model, fields } => {
                let fields = &fields[..fields.len().min(handling::MAX_FIELDS)];
                writer.u16(*model);
                writer.u8(fields.len() as u8);
                for (id, bits) in fields {
                    writer.u8(*id);
                    writer.u32(*bits);
                }
            }
            Message::Camera {
                mode,
                position,
                look_at,
                target,
                fov,
                ms,
            } => {
                writer.u8(*mode);
                for value in position.iter().chain(look_at) {
                    writer.f32(*value);
                }
                writer.u16(*target);
                writer.f32(*fov);
                writer.u16(*ms);
            }
            Message::CameraFade { out, ms, colour } => {
                writer.u8(*out as u8);
                writer.u16(*ms);
                for value in colour {
                    writer.u8(*value);
                }
            }
            Message::Actor {
                id,
                model,
                position,
                heading,
                flags,
            } => {
                writer.u8(*id);
                writer.u16(*model);
                for value in position {
                    writer.f32(*value);
                }
                writer.f32(*heading);
                writer.u8(*flags);
            }
            Message::Ghost {
                id,
                model,
                start_at,
                part,
                parts,
                bytes,
            } => {
                writer.u8(*id);
                writer.u16(*model);
                writer.u32(*start_at);
                writer.u16(*part);
                writer.u16(*parts);
                let bytes = &bytes[..bytes.len().min(MAX_SCRIPT_PART)];
                writer.u16(bytes.len() as u16);
                writer.bytes(bytes);
            }
            Message::Population { peds, vehicles } => {
                writer.u8(*peds as u8 | (*vehicles as u8) << 1);
            }
            Message::Mark {
                id,
                kind,
                position,
                toward,
                size,
            } => {
                writer.u8(*id);
                writer.u8(*kind);
                for value in position.iter().chain(toward) {
                    writer.f32(*value);
                }
                writer.f32(*size);
            }
            Message::Far { players } => {
                let count = players.len().min(MAX_FAR);
                writer.u8(count as u8);
                for (player_id, x, y) in &players[..count] {
                    writer.u16(*player_id);
                    writer.u16(*x as u16);
                    writer.u16(*y as u16);
                }
            }
            Message::World {
                hour,
                minute,
                weather,
            } => {
                writer.u8(*hour);
                writer.u8(*minute);
                writer.u8(*weather);
            }
            Message::Scores { total, rows } => {
                writer.u16(*total);
                writer.u8(rows.len().min(MAX_SCORE_ROWS) as u8);
                for row in rows.iter().take(MAX_SCORE_ROWS) {
                    writer.u16(row.player_id);
                    writer.u16(row.kills);
                    writer.u16(row.deaths);
                    writer.u16(row.ping_ms);
                }
            }
            Message::Spawn {
                placed,
                position,
                heading,
                health,
                armour,
                weapons,
            } => {
                writer.u8(*placed as u8);
                for value in position.iter() {
                    writer.f32(*value);
                }
                writer.f32(*heading);
                writer.u8(*health);
                writer.u8(*armour);
                let count = weapons.len().min(MAX_LOADOUT);
                writer.u8(count as u8);
                for (weapon, ammunition) in &weapons[..count] {
                    writer.u8(*weapon);
                    writer.u16(*ammunition);
                }
            }
            Message::Health {
                health,
                armour,
                by,
                weapon,
                part,
            } => {
                writer.u8(*health);
                writer.u8(*armour);
                writer.u16(*by);
                writer.u8(*weapon);
                writer.u8(*part);
            }
            Message::Projectile {
                player_id,
                weapon,
                position,
                velocity,
            } => {
                writer.u16(*player_id);
                writer.u8(*weapon);
                for value in position.iter().chain(velocity.iter()) {
                    writer.f32(*value);
                }
            }
            Message::Blast {
                player_id,
                weapon,
                position,
            } => {
                writer.u16(*player_id);
                writer.u8(*weapon);
                for value in position.iter() {
                    writer.f32(*value);
                }
            }
            Message::Death {
                player_id,
                killer,
                weapon,
            } => {
                writer.u16(*player_id);
                writer.u16(*killer);
                writer.u8(*weapon);
            }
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
                skin: reader.u16()?,
            },
            TYPE_LEFT => Message::Left {
                player_id: reader.u16()?,
            },
            TYPE_VEHICLES => {
                let count = reader.u8()? as usize;
                let mut vehicles = Vec::with_capacity(count.min(MAX_VEHICLE_ENTRIES));
                for _ in 0..count {
                    vehicles.push((reader.u32()?, VehicleState::read(&mut reader)?));
                }
                Message::Vehicles(vehicles)
            }
            TYPE_VEHICLE_SNAPSHOT => {
                let count = reader.u8()? as usize;
                let mut entries = Vec::with_capacity(count.min(MAX_VEHICLE_ENTRIES));
                for _ in 0..count {
                    entries.push(VehicleEntry {
                        vehicle_id: reader.u32()?,
                        time_ms: reader.u32()?,
                        model: reader.u16()?,
                        owner: reader.u16()?,
                        state: VehicleState::read(&mut reader)?,
                    });
                }
                Message::VehicleSnapshot(entries)
            }
            TYPE_VEHICLE_REGISTER => Message::VehicleRegister {
                token: reader.u32()?,
                model: reader.u16()?,
                state: VehicleState::read(&mut reader)?,
            },
            TYPE_VEHICLE_REGISTERED => Message::VehicleRegistered {
                token: reader.u32()?,
                vehicle_id: reader.u32()?,
            },
            TYPE_VEHICLE_OWNER => Message::VehicleOwner {
                vehicle_id: reader.u32()?,
                owner: reader.u16()?,
            },
            TYPE_VEHICLE_GONE => Message::VehicleGone {
                vehicle_id: reader.u32()?,
            },
            TYPE_SEAT_REFUSED => Message::SeatRefused {
                vehicle_id: reader.u32()?,
            },
            TYPE_VEHICLE_LOCK => Message::VehicleLock {
                vehicle_id: reader.u32()?,
                locked: reader.u8()? != 0,
            },
            TYPE_HIT => Message::Hit {
                target: reader.u16()?,
                weapon: reader.u8()?,
                part: reader.u8()?,
            },
            TYPE_VEHICLE_HIT => Message::VehicleHit {
                vehicle_id: reader.u32()?,
                player_id: reader.u16()?,
                weapon: reader.u8()?,
                part: reader.u8()?,
                damage: reader.u16()?,
                place: [reader.f32()?, reader.f32()?, reader.f32()?],
            },
            TYPE_VEHICLE_CRASH => Message::VehicleCrash {
                vehicle_id: reader.u32()?,
                by: reader.u32()?,
                time: reader.u32()?,
                part: reader.u8()?,
                place: [reader.f32()?, reader.f32()?, reader.f32()?],
                rotation: [reader.f32()?, reader.f32()?, reader.f32()?, reader.f32()?],
                push: [reader.f32()?, reader.f32()?, reader.f32()?],
                spin: [reader.f32()?, reader.f32()?, reader.f32()?],
            },
            TYPE_HURT => Message::Hurt {
                by: reader.u16()?,
                weapon: reader.u8()?,
            },
            TYPE_CHAT => Message::Chat {
                player_id: reader.u16()?,
                text: reader.short_string()?,
            },
            TYPE_SKIN => Message::Skin {
                player_id: reader.u16()?,
                skin: reader.u16()?,
            },
            TYPE_SCORES_ASK => Message::ScoresAsk,
            TYPE_POSE => {
                let (player_id, action, flags) = (reader.u16()?, reader.u8()?, reader.u8()?);
                let (library, name) = (reader.short_string()?, reader.short_string()?);
                if action > action::MAX
                    || flags & !pose_flags::ALL != 0
                    || library.len() > 23
                    || name.len() > 31
                {
                    return Err(WireError::Invalid);
                }
                Message::Pose {
                    player_id,
                    action,
                    flags,
                    library,
                    name,
                }
            }
            TYPE_STEALTH => Message::Stealth {
                killer: reader.u16()?,
                victim: reader.u16()?,
            },
            TYPE_SCRIPT => {
                let name = reader.short_string()?;
                let part = reader.u16()?;
                let parts = reader.u16()?;
                let length = reader.u16()? as usize;
                if length > MAX_SCRIPT_PART
                    || parts > MAX_SCRIPT_PARTS
                    || (parts != 0 && part >= parts)
                {
                    return Err(WireError::Invalid);
                }
                Message::Script {
                    name,
                    part,
                    parts,
                    bytes: reader.bytes(length)?.to_vec(),
                }
            }
            TYPE_TELL => {
                let name = reader.short_string()?;
                let length = reader.u16()? as usize;
                if length > MAX_SCRIPT_PART {
                    return Err(WireError::Invalid);
                }
                Message::Tell {
                    name,
                    data: reader.bytes(length)?.to_vec(),
                }
            }
            TYPE_CONTROLS => {
                let off = reader.u8()?;
                if off & !controls::ALL != 0 {
                    return Err(WireError::Invalid);
                }
                Message::Controls { off }
            }
            TYPE_COLLISIONS => {
                let player_id = reader.u16()?;
                let off = reader.u8()?;
                if off & !collisions::ALL != 0 {
                    return Err(WireError::Invalid);
                }
                Message::Collisions { player_id, off }
            }
            TYPE_HANDLING => {
                let model = reader.u16()?;
                let count = reader.u8()? as usize;
                if count > handling::MAX_FIELDS {
                    return Err(WireError::Invalid);
                }
                let mut fields = Vec::with_capacity(count);
                for _ in 0..count {
                    let id = reader.u8()?;
                    let bits = reader.u32()?;
                    if !handling::valid(id, bits) {
                        return Err(WireError::Invalid);
                    }
                    fields.push((id, bits));
                }
                Message::Handling { model, fields }
            }
            TYPE_CAMERA => {
                let mode = reader.u8()?;
                let position = [reader.f32()?, reader.f32()?, reader.f32()?];
                let look_at = [reader.f32()?, reader.f32()?, reader.f32()?];
                let target = reader.u16()?;
                let fov = reader.f32()?;
                let ms = reader.u16()?;
                let finite = position
                    .iter()
                    .chain(&look_at)
                    .all(|value| value.is_finite());
                if mode > camera::MAX
                    || !finite
                    || !fov.is_finite()
                    || !(0.0..=170.0).contains(&fov)
                {
                    return Err(WireError::Invalid);
                }
                Message::Camera {
                    mode,
                    position,
                    look_at,
                    target,
                    fov,
                    ms,
                }
            }
            TYPE_CAMERA_FADE => {
                let out = reader.u8()?;
                if out > 1 {
                    return Err(WireError::Invalid);
                }
                Message::CameraFade {
                    out: out == 1,
                    ms: reader.u16()?,
                    colour: [reader.u8()?, reader.u8()?, reader.u8()?],
                }
            }
            TYPE_ACTOR => {
                let id = reader.u8()?;
                let model = reader.u16()?;
                let position = [reader.f32()?, reader.f32()?, reader.f32()?];
                let heading = reader.f32()?;
                let flags = reader.u8()?;
                let finite = position.iter().all(|value| value.is_finite()) && heading.is_finite();
                if !finite || flags & !actor::ALL != 0 || (model != 0 && !is_ped_model(model)) {
                    return Err(WireError::Invalid);
                }
                Message::Actor {
                    id,
                    model,
                    position,
                    heading,
                    flags,
                }
            }
            TYPE_GHOST => {
                let id = reader.u8()?;
                let model = reader.u16()?;
                let start_at = reader.u32()?;
                let part = reader.u16()?;
                let parts = reader.u16()?;
                let length = reader.u16()? as usize;
                if length > MAX_SCRIPT_PART || (parts != 0 && part >= parts) || parts > 1000 {
                    return Err(WireError::Invalid);
                }
                Message::Ghost {
                    id,
                    model,
                    start_at,
                    part,
                    parts,
                    bytes: reader.bytes(length)?.to_vec(),
                }
            }
            TYPE_SIGNAL => {
                let name = reader.short_string()?;
                let length = reader.u16()? as usize;
                if length > MAX_SCRIPT_PART {
                    return Err(WireError::Invalid);
                }
                Message::Signal {
                    name,
                    data: reader.bytes(length)?.to_vec(),
                }
            }
            TYPE_HIDDEN => Message::Hidden {
                player_id: reader.u16()?,
            },
            TYPE_MOUNT => {
                let model = reader.u16()?;
                let position = [reader.f32()?, reader.f32()?, reader.f32()?];
                let heading = reader.f32()?;
                if !position.iter().all(|value| value.is_finite()) || !heading.is_finite() {
                    return Err(WireError::Invalid);
                }
                Message::Mount {
                    model,
                    position,
                    heading,
                    colours: [reader.u8()?, reader.u8()?],
                }
            }
            TYPE_HOLD => Message::Hold {
                on: reader.u8()? != 0,
                at: reader.u32()?,
            },
            TYPE_POPULATION => {
                let bits = reader.u8()?;
                Message::Population {
                    peds: bits & 1 != 0,
                    vehicles: bits & 2 != 0,
                }
            }
            TYPE_MARK => {
                let id = reader.u8()?;
                let kind = reader.u8()?;
                let position = [reader.f32()?, reader.f32()?, reader.f32()?];
                let toward = [reader.f32()?, reader.f32()?, reader.f32()?];
                let size = reader.f32()?;
                let finite = position
                    .iter()
                    .chain(&toward)
                    .all(|value| value.is_finite());
                if kind > mark::MAX || !finite || !size.is_finite() {
                    return Err(WireError::Invalid);
                }
                Message::Mark {
                    id,
                    kind,
                    position,
                    toward,
                    size,
                }
            }
            TYPE_FAR => {
                let count = reader.u8()? as usize;
                if count > MAX_FAR {
                    return Err(WireError::Invalid);
                }
                let mut players = Vec::with_capacity(count);
                for _ in 0..count {
                    players.push((reader.u16()?, reader.u16()? as i16, reader.u16()? as i16));
                }
                Message::Far { players }
            }
            TYPE_WORLD => {
                let (hour, minute, weather) = (reader.u8()?, reader.u8()?, reader.u8()?);
                if hour > 23 || minute > 59 || weather > MAX_WEATHER {
                    return Err(WireError::Invalid);
                }
                Message::World {
                    hour,
                    minute,
                    weather,
                }
            }
            TYPE_SCORES => {
                let total = reader.u16()?;
                let count = reader.u8()? as usize;
                if count > MAX_SCORE_ROWS {
                    return Err(WireError::Invalid);
                }
                let mut rows = Vec::with_capacity(count);
                for _ in 0..count {
                    rows.push(ScoreRow {
                        player_id: reader.u16()?,
                        kills: reader.u16()?,
                        deaths: reader.u16()?,
                        ping_ms: reader.u16()?,
                    });
                }
                Message::Scores { total, rows }
            }
            TYPE_SPAWN => {
                let placed = match reader.u8()? {
                    0 => false,
                    1 => true,
                    _ => return Err(WireError::Invalid),
                };
                let position = [reader.f32()?, reader.f32()?, reader.f32()?];
                let heading = reader.f32()?;
                let health = reader.u8()?;
                let armour = reader.u8()?;
                let count = reader.u8()? as usize;
                let mut weapons = Vec::with_capacity(count.min(MAX_LOADOUT));
                for _ in 0..count {
                    weapons.push((reader.u8()?, reader.u16()?));
                }
                Message::Spawn {
                    placed,
                    position,
                    heading,
                    health,
                    armour,
                    weapons,
                }
            }
            TYPE_HEALTH => Message::Health {
                health: reader.u8()?,
                armour: reader.u8()?,
                by: reader.u16()?,
                weapon: reader.u8()?,
                part: reader.u8()?,
            },
            TYPE_PROJECTILE => Message::Projectile {
                player_id: reader.u16()?,
                weapon: reader.u8()?,
                position: [reader.f32()?, reader.f32()?, reader.f32()?],
                velocity: [reader.f32()?, reader.f32()?, reader.f32()?],
            },
            TYPE_BLAST => Message::Blast {
                player_id: reader.u16()?,
                weapon: reader.u8()?,
                position: [reader.f32()?, reader.f32()?, reader.f32()?],
            },
            TYPE_DEATH => Message::Death {
                player_id: reader.u16()?,
                killer: reader.u16()?,
                weapon: reader.u8()?,
            },
            _ => return Ok(None),
        };
        if !reader.is_empty() {
            return Err(WireError::Invalid);
        }
        Ok(Some(message))
    }
}

/// A line of chat as the server passes it on: no control characters, at most `MAX_CHAT_CHARS`, no space around
/// it. Empty when nothing is left.
pub fn clean_chat(text: &str) -> String {
    let cleaned: String = text
        .chars()
        .filter(|character| !character.is_control())
        .take(MAX_CHAT_CHARS)
        .collect();
    cleaned.trim().to_string()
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
            vehicle_id: 70_000,
            seat: 0,
            steer: -128,
            lean: -128,
            stick: [127, -128],
            keys: drive_keys::ALL,
            gas: 255,
            brake: 3,
            ..state
        };
        round_trip(Message::State(driving));
        assert_eq!(
            Message::State(driving).encode_body().len(),
            driving.wire_length()
        );
        let vehicle = VehicleState {
            position: [1.0, 2.0, 3.0],
            rotation: [0.0, 0.0, 0.6, 0.8],
            velocity: [4.0, 5.0, 6.0],
            turn_speed: [0.0, 0.0, 1.5],
            panels: 0x0123_0123,
            doors: 0o412304,
            health: 640,
            engine: 200,
            wheels: 0b10_01_00_01,
            lights: 0b01_00_01_00,
            flags: vehicle_flags::WRECKED | vehicle_flags::SIREN,
            colours: [3, 126, 0, 1],
            open: 0b11_00_01_00_00_10,
            spin: 200,
            gear: -127,
            part: 2000,
            gun: [-31416, 5000],
            tow: 70_001,
        };
        assert!(vehicle.is_valid());
        assert!(!VehicleState {
            open: 1 << 12,
            ..vehicle
        }
        .is_valid());
        assert!(!VehicleState {
            doors: 5,
            ..vehicle
        }
        .is_valid());
        assert!(!VehicleState {
            wheels: 3,
            ..vehicle
        }
        .is_valid());
        assert!(!VehicleState {
            lights: 2,
            ..vehicle
        }
        .is_valid());
        assert!(!VehicleState {
            health: 20000,
            ..vehicle
        }
        .is_valid());
        // every bit of the flags has a meaning now: none is refused
        assert!(VehicleState {
            flags: vehicle_flags::IN_WATER,
            ..vehicle
        }
        .is_valid());
        assert!(!VehicleState {
            gear: -128,
            ..vehicle
        }
        .is_valid());
        round_trip(Message::Vehicles(vec![(7, vehicle), (8, vehicle)]));
        let entry = VehicleEntry {
            vehicle_id: 7,
            time_ms: 55,
            model: 411,
            owner: 3,
            state: vehicle,
        };
        round_trip(Message::VehicleSnapshot(vec![entry]));
        assert_eq!(
            Message::VehicleSnapshot(vec![entry]).encode_body().len(),
            1 + VehicleEntry::WIRE_LENGTH
        );
        round_trip(Message::VehicleRegister {
            token: 1,
            model: 411,
            state: vehicle,
        });
        round_trip(Message::VehicleRegistered {
            token: 1,
            vehicle_id: 7,
        });
        round_trip(Message::VehicleOwner {
            vehicle_id: 7,
            owner: 2,
        });
        round_trip(Message::VehicleGone { vehicle_id: 7 });
        round_trip(Message::SeatRefused { vehicle_id: 7 });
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
            skin: 0,
        });
        round_trip(Message::Left { player_id: 7 });
        let fighting = PlayerState {
            flags: state_flags::FIGHTING | state_flags::RELOADING,
            armour: 60,
            fight: MAX_FIGHT_COMMAND,
            strike: 255,
            ..state
        };
        assert!(fighting.commands_are_valid());
        round_trip(Message::State(fighting));
        assert_eq!(
            Message::State(fighting).encode_body().len(),
            PlayerState::WIRE_LENGTH + PlayerState::FIGHT_WIRE_LENGTH
        );
        assert!(!PlayerState {
            fight: MAX_FIGHT_COMMAND + 1,
            ..fighting
        }
        .commands_are_valid());
        assert!(!PlayerState {
            armour: FULL_ARMOUR + 1,
            ..state
        }
        .commands_are_valid());
        round_trip(Message::Hit {
            target: 3,
            weapon: 24,
            part: PART_HEAD,
        });
        round_trip(Message::VehicleHit {
            vehicle_id: 9,
            player_id: 3,
            weapon: 31,
            part: 14,
            damage: 30,
            place: [1.0, 2.0, 3.0],
        });
        round_trip(Message::VehicleCrash {
            vehicle_id: 9,
            by: 4,
            time: 123_456,
            part: 1,
            place: [10.0, 20.0, 30.0],
            rotation: [0.0, 0.0, 0.6, 0.8],
            push: [1.0, -2.0, 3.0],
            spin: [0.1, 0.2, -0.3],
        });
        round_trip(Message::Hurt { by: 3, weapon: 37 });
        round_trip(Message::VehicleLock {
            vehicle_id: 7,
            locked: true,
        });
        round_trip(Message::Skin {
            player_id: 3,
            skin: 105,
        });
        round_trip(Message::ScoresAsk);
        round_trip(Message::Pose {
            player_id: 7,
            action: action::DANCE_2,
            flags: pose_flags::LOOP | pose_flags::UPPER_BODY,
            library: "DANCING".into(),
            name: "dnce_M_b".into(),
        });
        round_trip(Message::Stealth {
            killer: 3,
            victim: 9,
        });
        round_trip(Message::Far {
            players: vec![(1, -3000, 2999), (65000, 0, -1)],
        });
        round_trip(Message::Hidden { player_id: 7 });
        round_trip(Message::Script {
            name: "hud".into(),
            part: 1,
            parts: 3,
            bytes: b"sao.rect(0, 0, 10, 10)".to_vec(),
        });
        round_trip(Message::Tell {
            name: "go".into(),
            data: b"{\"at\":5}".to_vec(),
        });
        round_trip(Message::Mount {
            model: 560,
            position: [1.0, -2.0, 3.5],
            heading: 1.5,
            colours: [3, 126],
        });
        round_trip(Message::Hold {
            on: true,
            at: 123456,
        });
        round_trip(Message::Ghost {
            id: 1,
            model: 560,
            start_at: 99_000,
            part: 0,
            parts: 2,
            bytes: vec![7; GHOST_FRAME],
        });
        round_trip(Message::Controls {
            off: controls::EXIT_VEHICLE,
        });
        round_trip(Message::Signal {
            name: "menu:pick".into(),
            data: b"{\"course\":2}".to_vec(),
        });
        round_trip(Message::Population {
            peds: false,
            vehicles: true,
        });
        round_trip(Message::Handling {
            model: 560,
            fields: vec![(0, 1400.0f32.to_bits()), (10, 5), (14, b'4' as u32)],
        });
        round_trip(Message::Camera {
            mode: camera::WATCH,
            position: [1.0, 2.0, 3.0],
            look_at: [4.0, 5.0, 6.0],
            target: 9,
            fov: 70.0,
            ms: 1500,
        });
        round_trip(Message::CameraFade {
            out: true,
            ms: 500,
            colour: [0, 0, 0],
        });
        round_trip(Message::Collisions {
            player_id: 7,
            off: collisions::PLAYERS,
        });
        round_trip(Message::Actor {
            id: 3,
            model: 217,
            position: [2488.0, -1664.25, 13.3],
            heading: 1.57,
            flags: actor::SOLID,
        });
        round_trip(Message::Mark {
            id: 2,
            kind: mark::FINISH,
            position: [1.0, 2.0, 3.0],
            toward: [4.0, 5.0, 6.0],
            size: 6.0,
        });
        round_trip(Message::State(PlayerState {
            flags: state_flags::SURF | state_flags::BODY,
            body: body::JETPACK,
            surf_vehicle: 77,
            surf_offset: [0.5, -1.25, 1.0],
            ..PlayerState::default()
        }));
        round_trip(Message::World {
            hour: 22,
            minute: 30,
            weather: 8,
        });
        round_trip(Message::Scores {
            total: 1000,
            rows: vec![ScoreRow {
                player_id: 3,
                kills: 12,
                deaths: 4,
                ping_ms: 38,
            }],
        });
        assert!(is_ped_model(0) && is_ped_model(105) && is_ped_model(299));
        assert!(!is_ped_model(8) && !is_ped_model(300) && !is_ped_model(400));
        round_trip(Message::Chat {
            player_id: 3,
            text: "gg la team 🎉".to_string(),
        });
        assert_eq!(clean_chat("  salut\n\u{7} 👋  "), "salut 👋");
        assert_eq!(
            clean_chat(&"🔥".repeat(500)).chars().count(),
            MAX_CHAT_CHARS
        );
        assert_eq!(clean_chat(" \n "), "");
        round_trip(Message::Spawn {
            placed: true,
            position: [1.0, 2.0, 3.0],
            heading: 0.5,
            health: 100,
            armour: 50,
            weapons: vec![(24, 500), (16, 5)],
        });
        round_trip(Message::Health {
            health: 40,
            armour: 0,
            by: 2,
            weapon: 16,
            part: 3,
        });
        round_trip(Message::Projectile {
            player_id: 4,
            weapon: 16,
            position: [1.0, 2.0, 3.0],
            velocity: [10.0, 0.0, 5.0],
        });
        round_trip(Message::Blast {
            player_id: 4,
            weapon: 16,
            position: [1.0, 2.0, 3.0],
        });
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
