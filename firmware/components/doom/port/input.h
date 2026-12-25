#pragma once

// Player input: touchscreen controls (see ui.c), the BOOT button, and a serial keyboard
// fallback for bring-up. input_poll() is called from the engine's I_ProcessKeyEvents() once
// per tic and translates the current physical state into Doom key events.
void input_init(void);
void input_poll(void);
