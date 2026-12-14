# Sketchbox

A general-purpose video renderer for C++ sketches, with a Processing-style API. It draws on the GPU and exports with NVENC, as fast as the graphics card can encode. Use it for animations, motion graphics, data visualizations, generative art: anything you can draw frame by frame.

- **Sketches**: each one is a folder in `sketches/` with one `.cpp` file (plus an optional `data/` folder), like Processing.
- **Run**: the app compiles the sketch with Visual Studio's C++ compiler in about 1–2 s and plays it in the preview.
- **Live edits**: press Ctrl+S, or save from another editor. The sketch rebuilds and stays at the same frame.
- **Timeline**: play, pause and scrub through the video; every frame is reachable.
- **Export video**: writes an MP4 at the sketch's frame rate, uncapped. A progress card shows the live frame, fps and time left, and you can cancel.

## Requirements
- Windows 10/11 with an OpenGL 3.3 graphics driver.
- Visual Studio 2022 with **Desktop development with C++** (it compiles both the app and the sketches).
- `ffmpeg.exe` on PATH, in `Sketchbox\ffmpeg\`, or in `C:\Program Files\ffmpeg*\bin`. NVENC is used on NVIDIA cards; otherwise it falls back to x264.

## Build and start
```
build.bat
bin\Sketchbox.exe
```

## Keys
| Key | Action |
|---|---|
| Ctrl+R / F5 | Run (build and play from the start) |
| Ctrl+S | Save, rebuild, keep the current frame |
| Ctrl+E | Export video |
| Ctrl+N | New sketch |
| Space | Play / pause (when the preview has focus) |
| Left / Right | One frame back / forward |
| Home / End | First / last frame |
| Esc | Cancel an export |

## Writing a sketch
```cpp
#include "sketchbox.h"

PFont font;

void setup() {
  size(1920, 1080);
  frameRate(60);
  setLength(10 * 60);              // 10 seconds
  font = loadFont("Segoe UI");     // installed font, or a .ttf / .otf in data/
}

void draw() {                      // frame() = 0, 1, 2, ...
  background(17);
  fill(79, 140, 255);
  rect(100 + frame(), 400, 300, 80, 12);
  fill(255);
  textFont(font, 48);
  text("frame " + std::to_string(frame()), 100, 300);
}

void seek(int frame) { }           // optional: called after a jump, to snap smoothed values
```

The API follows Processing:
- **Shapes and style:** `background`, `fill` / `stroke` (gray, r,g,b, alpha), `noFill`, `noStroke`, `strokeWeight`, `rect` (with corner radii, quadratic corners like Processing), `ellipse`, `line`, `triangle`, `rectMode` / `imageMode`, `clip`.
- **Images:** `image`, `tint`, `loadImage`, `resizeImage` (Processing's resize), `roundImage`, `preloadImages` (parallel decode), `freeImage`.
- **Text:** `loadFont`, `textFont`, `textAlign`, `text` (sub-pixel placement), `textWidth`, `textAscent` / `textDescent`, `fontHas`.
- **Files:** `loadStrings`, `loadText`, `sketchPath`, `println`.
- **Helpers:** `lerp`, `map`, `constrain`, `lerpColor`.

Colours are `0xAARRGGBB` (`hexColor(0x4F8CFF)`, `color4(r,g,b,a)`, `gray(v)`).

## Included sketch
`hello`: a minimal example. Copy it, or press Ctrl+N, to start your own.

## Install
Run `build.bat`, then `powershell -ExecutionPolicy Bypass -File install.ps1` to add Sketchbox to the Start menu and the desktop (`-Uninstall` removes both). The icon comes from `assets/icon.svg`; `assets/sketchbox.ico` and the PNGs are rendered from it (headless Edge, then Pillow).

## Code editor
Line numbers, smooth scrolling, a draggable scrollbar (with markers for errors, find hits and the cursor), syntax colours, matching brackets, highlighted occurrences of the word under the cursor, indent guides, auto-closing brackets and quotes, and compile errors marked on their lines (hover for the message). Hover a sketch function to see its signature.

| Key / mouse | Action |
|---|---|
| Ctrl+click | Jump to the definition of a variable or function |
| Double / triple click | Select word / line (drag to extend) |
| Ctrl+F, Enter / Shift+Enter, F3, Esc | Find, next / previous, close |
| Ctrl+Z / Ctrl+Y (Ctrl+Shift+Z) | Undo / redo |
| Ctrl+D | Duplicate line or selection |
| Ctrl+Shift+K, Shift+Del | Delete line |
| Alt+Up / Alt+Down | Move lines |
| Ctrl+/ | Toggle // comment |
| Tab / Shift+Tab, Ctrl+] / Ctrl+[ | Indent / outdent |
| Ctrl+L | Select line |
| Ctrl+Enter / Ctrl+Shift+Enter | New line below / above |
| Home | First non-space character, then column 1 |

The code font is JetBrains Mono when installed, then Cascadia Mono, then Consolas.

## Layout
- `src/`: the app (`app.cpp`), renderer (`engine.cpp`), TrueType / OpenType reader and rasterizer (`font.cpp`), GL loader (`gl.cpp`), NVENC exporter (`exporter.cpp`), and the sketch compiler (`builder.cpp`).
- `include/sketchbox.h`: the sketch API.

## License
MIT, see [LICENSE](LICENSE).
