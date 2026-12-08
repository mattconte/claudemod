# ClaudeMod - MOD/S3M/XM Module Player

A tracker module player (ProTracker MOD, Scream Tracker 3 S3M and FastTracker 2 XM) written in C++ with SDL2 audio output and real-time visualization.

## Features

- MOD (ProTracker/Soundtracker), S3M (Scream Tracker 3) and XM (FastTracker 2) loading
- High-quality audio playback with linear interpolation
- Real-time channel VU meters
- Visual channel activity indicators
- Panning visualization
- Multi-channel support (up to 32 channels)
- Pattern/order/row display
- SDL2 audio and graphics

## Building

```bash
make          # build/libclaudemodplayer.a and the player, ./claudemod
make lib      # just the library, which needs no SDL
make clean
```

## Requirements

- A C++14 compiler
- SDL2, for the player: `sdl2-config` (Homebrew's `brew install sdl2`, or a
  Linux distribution's `libsdl2-dev`), or on macOS `SDL2.framework` in
  `/Library/Frameworks`
- `font5x7.h`, the 5x7 bitmap font the visualizer draws its text with. It's
  included here; the Makefile also finds it in `../font5x7`, or set
  `FONT5X7=<its directory>`

## Using the replayer in your own program

The loaders and the replayer are a library of their own,
`build/libclaudemodplayer.a`, with no SDL in it. Include `xmplayer.h` and
render 16-bit stereo:

```cpp
#include "xmplayer.h"

xm::XMPlayer player;
player.setMixerFrequency(44100);
if (player.loadModule("song.s3m")) {
    player.seek(0, 0);          // optional: start at an order and row
    player.play();
    int16_t buffer[2 * 1024];   // interleaved left, right
    player.render(buffer, 1024);
}
```

The [Second Reality port](https://github.com/mattconte/second-reality) plays
the demo's music this way.

## Usage

```bash
./claudemod <module.mod|.s3m|.xm>
```

### Controls

- **SPACE** - Play/Pause toggle
- **LEFT/RIGHT** - Scroll the pattern view's channels
- **1-9, 0** - Mute/unmute channels 1-10; **M** mute all, **U** unmute all
- **I** - Interpolation on/off
- **ESC** - Quit application

## Architecture

### XM Format Parser (`xmmodule.cpp`)

- Reads XM file format headers
- Parses patterns with packed note data
- Loads instruments with envelopes
- Handles sample data (8-bit and 16-bit, delta-encoded)
- Supports looping (forward and ping-pong)

### Playback Engine (`xmplayer.cpp`)

- Multi-channel mixer
- Pattern/row/tick sequencing
- Effect processing (tempo, volume, panning, pattern jump, etc.)
- Envelope processing (volume and panning)
- Sample interpolation and looping
- VU meter calculation

### SDL Integration (`main.cpp`)

- SDL2 audio callback for real-time playback
- SDL2 renderer for visualization
- Per-channel VU meters with gradient colors
- Channel activity and panning display
- Thread-safe audio/video synchronization

## Format Support

All three formats load into XM-style patterns and instruments and play through
one engine (`xmplayer.cpp`) with FT2/PT effect semantics:

- MOD: ProTracker period table and finetune, 15-sample Soundtracker modules,
  Amiga LRRL channel panning at pt2play's default 20% stereo separation
- S3M: effects stored raw and translated at playback with ST3's shared effect
  memory; pitch from each sample's C-2 speed (ST3 period formula); default
  channel panning from the header (L/R channel types, pan table)
- XM: linear and Amiga frequency tables, effect memory, volume and panning
  envelopes (sustain/loop), fadeout, instrument autovibrato
- Effects: 0-F including all Exy, XM G H K L P R T X, the full XM volume
  column (slides, fine slides, vibrato, panning, panning slides, tone porta)
- Sample looping (forward and ping-pong), samples over 64K frames
- Linear interpolation (on by default, as in st3play/ft2play; I toggles it)
- Glissando (E3x/S1x) and ST3.00 fast volume slides (S3M header flag 0x40)

Not implemented: S3M AdLib instruments, IT/MPTM formats.

## Visualization

The visualizer displays:

1. **Info Bar** (top section):
   - Module name (blue bar)
   - Current order/pattern/row (lighter blue)
   - Tempo/BPM info (darker blue)

2. **VU Meters** (main section):
   - Per-channel vertical bars
   - Color gradient: green → yellow → red (based on volume)
   - White dots above channels show active notes
   - Blue indicators below show stereo panning position

## License

MIT; see [LICENSE](LICENSE).

## Notes

XM files can be found in various online module archives. Some popular sources:
- The Mod Archive (modarchive.org)
- ModLand (modland.com)

FastTracker 2 was created by Fredrik "Mr. H" Huss and Magnus "Vogue" Högdahl of Triton.
