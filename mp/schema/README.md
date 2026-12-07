# mp/schema

The one description of the scripting API: `api.json`. The scripting layers (TypeScript first; Lua for MTA's gamemodes
and Pawn for SA-MP's as compatibility layers) are generated from it, so they can't drift apart.

- `events`: what the server tells a gamemode, each with its fields.
- `calls`: what a gamemode asks of the server, each with its fields. The server answers each one: done, or refused
  and why.
- A field's type is `player` (its id), `int`, `number`, `text`, `bool`, `position` (`[x, y, z]`), a list (`T[]`),
  and optional with a trailing `?`.

`node mp/sdk/tools/generate.mjs` writes `mp/sdk/src/protocol.ts` from it. The server's side is
`mp/server/src/gamemode.rs`; `mp/server/tests/gamemode.rs` fails when its lists and this file differ.

The network protocol isn't here: it is `mp/core`'s Rust types, shared by the server and the game
(docs/architecture.md, decision 7).
