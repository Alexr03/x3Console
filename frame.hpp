// Drawing the console inside the game's own frames. frame.cpp hooks the frame; x3console.cpp gives it the picture.
#pragma once

#include <string>

// Hooks the making of swap chains, once, before the game makes its own.
void frame_install();

// The console's picture, copied: 32-bit pixels, top row first, `width` by `height`, for a game window
// `game_height` high. Null pixels: nothing is to be drawn.
void frame_show(const void* pixels, int width, int height, int game_height);

// The console is in the game's frames now: one was drawn with it in the last moments.
bool frame_ready();

// A line for x3console.log.
void console_log(const std::string& text);
