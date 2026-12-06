# mp/schema

The one description of the scripting API. The scripting layers (TypeScript first; Lua for MTA's gamemodes and Pawn
for SA-MP's as compatibility layers) are generated from it, so they can't drift apart.

The network protocol isn't here: it is `mp/core`'s Rust types, shared by the server and the game
(docs/architecture.md, decision 7).

Empty for now: the format is chosen with the scripting work (phase 4).
