// mp/client's interface to the game: the only header a hook includes (mp/README.md, "Hooks"). Plain C declarations,
// as the game's units are built as C++98.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// once, when the game's renderer has started
void MpClientStart(void);
// once a turn of the main loop while a game is being played
void MpClientFrame(void);
// once, before the game shuts down
void MpClientStop(void);

#ifdef __cplusplus
}
#endif
