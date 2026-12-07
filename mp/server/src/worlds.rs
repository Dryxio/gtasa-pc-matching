//! What a gamemode shapes a player's game with: the world it is in (it sees, and is seen by, those of the same one
//! only), the vehicle it is given, being held where it is, and the places it is waited for at.

use std::time::{Duration, Instant};

use sao_core::proto::{mark, Message, PlayerState, VEHICLE_MODELS};

use crate::{distance, Player, Server};

/// How far from where it is held a player's sample may be and still be taken.
pub(crate) const HELD_SLACK: f32 = 3.0;
/// How much earlier than it came a sample's own time is believed, for when a place was reached (ms).
const STAMP_SLACK: u32 = 250;
/// The most places a player is waited for at.
const MAX_WATCHES: usize = 16;

/// The places of `player`'s that the way from its last sample to `state` goes through, taken off its list: each
/// one's number and when it was reached on the server's clock (ms), between the two samples' own times, which
/// are believed no further than `STAMP_SLACK` before `clock` (when the second came).
pub(crate) fn reached(
    player: &mut Player,
    state: &PlayerState,
    sent: u32,
    clock: u32,
) -> Vec<(u8, f64)> {
    let Some((before, before_ms, _)) = player.sample else {
        return Vec::new();
    };
    let (from, to) = (before.position, state.position);
    let along = [to[0] - from[0], to[1] - from[1], to[2] - from[2]];
    let length = along.iter().map(|value| value * value).sum::<f32>();
    let mut found = Vec::new();
    player.watches.retain(|&(id, place, radius)| {
        // the point of the way nearest to the place
        let amount = if length > 0.0 {
            ((0..3).map(|i| (place[i] - from[i]) * along[i]).sum::<f32>() / length).clamp(0.0, 1.0)
        } else {
            1.0
        };
        let nearest = [
            from[0] + along[0] * amount,
            from[1] + along[1] * amount,
            from[2] + along[2] * amount,
        ];
        if distance(&nearest, &place) > radius {
            return true;
        }
        // where the way first comes within the radius, not where it is nearest
        let inside = (radius * radius - distance(&nearest, &place).powi(2))
            .max(0.0)
            .sqrt();
        let entered = if length > 0.0 {
            (amount - inside / length.sqrt()).clamp(0.0, 1.0)
        } else {
            1.0
        };
        let took = sent.wrapping_sub(before_ms).min(1000) as f64;
        let stamp = before_ms as f64 + took * entered as f64;
        let earliest = clock.saturating_sub(STAMP_SLACK) as f64;
        found.push((id, stamp.clamp(earliest.min(clock as f64), clock as f64)));
        false
    });
    found
}

impl Server {
    pub(crate) fn world_of(&mut self, player_id: u16) -> u32 {
        self.player_by_id(player_id)
            .map_or(0, |player| player.world)
    }

    /// Puts the player in that world, with the vehicle it drives and those sat in it: they are no longer seen by
    /// the world they leave, nor see it.
    pub(crate) fn set_world(&mut self, player_id: u16, world: u32) {
        let Some(player) = self.player_by_id(player_id) else {
            return;
        };
        if player.world == world {
            return;
        }
        // the vehicle it drives goes with it, and its passengers
        let driven = player
            .seat
            .filter(|&(_, seat)| seat == 0)
            .map(|(vehicle, _)| vehicle);
        let mut moved = vec![player_id];
        if let Some(vehicle) = driven.and_then(|id| self.vehicles.get_mut(&id)) {
            vehicle.world = world;
            moved.extend(
                vehicle
                    .seats
                    .iter()
                    .filter(|&&id| id != 0 && id != player_id),
            );
        }
        let vehicle_worlds: Vec<(u32, u32)> = self
            .vehicles
            .values()
            .map(|vehicle| (vehicle.id, vehicle.world))
            .collect();
        for player in self.players.values_mut() {
            if moved.contains(&player.id) {
                player.world = world;
                // nobody it knew is where it can see: those of its new world are told to it again
                player
                    .connection
                    .queue_reliable(&Message::Hidden { player_id: 0 });
                player.last_sent.clear();
            } else {
                for &id in &moved {
                    player
                        .connection
                        .queue_reliable(&Message::Hidden { player_id: id });
                    if let Some(sent) = player.last_sent.get_mut(id as usize) {
                        *sent = 0;
                    }
                }
            }
            // the vehicles it was told of that aren't of its world are gone from its game
            let own_world = player.world;
            let gone: Vec<u32> = player
                .vehicle_last_sent
                .keys()
                .copied()
                .filter(|id| {
                    vehicle_worlds
                        .iter()
                        .any(|&(vehicle, of)| vehicle == *id && of != own_world)
                })
                .collect();
            for vehicle_id in gone {
                player.vehicle_last_sent.remove(&vehicle_id);
                player
                    .connection
                    .queue_reliable(&Message::VehicleGone { vehicle_id });
            }
        }
    }

    /// Gives the player a vehicle of that model there, at its wheel (its game makes it and registers it), in place
    /// of the one it was last given so; `model` 0 takes that one away.
    pub(crate) fn mount(
        &mut self,
        player_id: u16,
        model: u16,
        place: Option<([f32; 3], f32)>,
    ) -> Result<(), String> {
        if model != 0 && !VEHICLE_MODELS.contains(&model) {
            return Err(format!("{model} isn't a vehicle's model"));
        }
        self.take_given(player_id);
        let Some(player) = self.player_by_id(player_id) else {
            return Err("no such player".into());
        };
        if model == 0 {
            player.connection.queue_reliable(&Message::Mount {
                model,
                position: [0.0; 3],
                heading: 0.0,
            });
            return Ok(());
        }
        if !player.alive {
            return Err("the player is dead".into());
        }
        let (position, heading) = match (place, player.sample) {
            (Some(place), _) => place,
            (None, Some((state, _, _))) => (state.position, state.heading),
            (None, None) => return Err("where? the player's place isn't known yet".into()),
        };
        // its samples count from when its game says it's there, and the vehicle it registers next is the one
        player.mounting = true;
        player.awaiting = Some(position);
        player.sample = None;
        player.seat = None;
        player.jacking = None;
        if let Some((held, _)) = player.held.as_mut() {
            *held = position;
        }
        player.connection.queue_reliable(&Message::Mount {
            model,
            position,
            heading,
        });
        Ok(())
    }

    /// The vehicles the server gave the player are no longer the world's.
    pub(crate) fn take_given(&mut self, player_id: u16) {
        let given: Vec<u32> = self
            .vehicles
            .values()
            .filter(|vehicle| vehicle.given == player_id)
            .map(|vehicle| vehicle.id)
            .collect();
        for vehicle_id in given {
            self.vehicles.remove(&vehicle_id);
            for player in self.players.values_mut() {
                if player.seat.is_some_and(|(id, _)| id == vehicle_id) {
                    player.seat = None;
                }
                player.vehicle_last_sent.remove(&vehicle_id);
                player
                    .connection
                    .queue_reliable(&Message::VehicleGone { vehicle_id });
            }
        }
    }

    /// Holds the player where it is (where it was last put), or lets it go `after` from now: the moment on the
    /// server's clock (ms) is given back, and every game lets go at it.
    pub(crate) fn hold(
        &mut self,
        player_id: u16,
        on: bool,
        after: Duration,
        now: Instant,
    ) -> Result<u32, String> {
        let at = self.clock_ms().wrapping_add(after.as_millis() as u32);
        let Some(player) = self.player_by_id(player_id) else {
            return Err("no such player".into());
        };
        if on {
            let place = player
                .awaiting
                .or(player.sample.map(|(state, _, _)| state.position))
                .ok_or("where? the player's place isn't known yet")?;
            player.held = Some((place, None));
        } else if let Some((_, until)) = player.held.as_mut() {
            *until = Some(now + after);
        }
        player.connection.queue_reliable(&Message::Hold {
            on,
            at: if on { 0 } else { at.max(1) },
        });
        Ok(at)
    }

    /// Waits for the player at that place: the gamemode is told when its way goes within `radius` of it, once.
    pub(crate) fn watch(
        &mut self,
        player_id: u16,
        id: u8,
        place: [f32; 3],
        radius: f32,
    ) -> Result<(), String> {
        let Some(player) = self.player_by_id(player_id) else {
            return Err("no such player".into());
        };
        player.watches.retain(|&(known, _, _)| known != id);
        if player.watches.len() >= MAX_WATCHES {
            return Err(format!(
                "a player is waited for at {MAX_WATCHES} places at most"
            ));
        }
        player.watches.push((id, place, radius));
        Ok(())
    }

    /// No longer waits for the player at that place (`None`: at any).
    pub(crate) fn unwatch(&mut self, player_id: u16, id: Option<u8>) {
        if let Some(player) = self.player_by_id(player_id) {
            player
                .watches
                .retain(|&(known, _, _)| id.is_some_and(|id| id != known));
        }
    }

    /// Shows the player a mark of the world's (`kind` NONE takes it away).
    pub(crate) fn mark(
        &mut self,
        player_id: u16,
        id: u8,
        kind: u8,
        position: [f32; 3],
        toward: [f32; 3],
        size: f32,
    ) -> Result<(), String> {
        if kind > mark::MAX {
            return Err(format!("{kind} isn't a kind of mark"));
        }
        let Some(player) = self.player_by_id(player_id) else {
            return Err("no such player".into());
        };
        player.connection.queue_reliable(&Message::Mark {
            id,
            kind,
            position,
            toward,
            size,
        });
        Ok(())
    }
}
