# Dark-Sync About cracktro

The `About` entry in the native PS5 interface opens a full-screen demoscene cracktro drawn with
the kit's OpenGL `gfx::DrawList`. It runs continuously while open and is not just a static
credits panel:

- **Starfield** — perspective starfield on every tableau, stronger on the opening and closing
  scenes.
- **Neon logo** — `DARK-SYNC` pixel logo with a coloured sine wave and optional feedback trails.
- **Sine scroller** — the same message scrolls at the bottom of the About screen and in the
  main screen ticker.
- **Eight tableaux** — a new tableau starts automatically every **10 seconds**. Each tableau
  combines several classic demoscene effects on the same screen.

## Screenshots

All screenshots below are host-rendered frames of the native app (`savesync` tour snapshots,
1920 x 1080, converted to JPEG for the docs).

### 1. Copper bars, starfield and logo trails

Raster/copper bars sweeping across a starfield, with neon logo feedback trails.

![Copper bars and starfield](screenshots/cracktro-copper.jpg)

### 2. Plasma, moire, glitch, dithering and halftone

Animated interference plasma with quantised/dithered cells, moire rings, a halftone dot band
and horizontal glitch slices.

![Plasma, moire and halftone](screenshots/cracktro-plasma.jpg)

### 3. Tunnel, twisted bars and radial zoom blur

Concentric tunnel rings moving toward the viewer, radial zoom-streak blur and two twisted
ribbon bars with bright rims.

![Tunnel and twisted bars](screenshots/cracktro-tunnel.jpg)

### 4. Fire, water ripples and metaballs

Water surface with interference ripples on the top half, procedural fire on the bottom half,
and glowing metaballs floating across the horizon.

![Fire, water ripples and metaballs](screenshots/cracktro-fire-water.jpg)

### 5. Wireframe, flat shading, Phong shading and Glenz vectors

A rotating wireframe cube, a flat-shaded sphere, a glossy Phong-shaded sphere with glow and a
Glenz-vector polygon with translucent glowing edges.

![Wireframe, flat, Phong and Glenz vectors](screenshots/cracktro-vectors.jpg)

### 6. Sphere/environment mapping and cube mapping/reflections

A sphere mapped with lat/long environment bands and a rotating cube with environment-mapped
faces, depth-sorted faces and a reflection hint below.

![Sphere mapping and cube reflections](screenshots/cracktro-env-cube.jpg)

### 7. Bobs, shadebobs, dot sphere/morphing and particles

Shadebob trails, blitter objects with shadows, a dot sphere morphing toward a torus, and
drifting particle embers/sparkles.

![Bobs, shadebobs, dot sphere and particles](screenshots/cracktro-bobs-dots.jpg)

### 8. Bloom, god rays, feedback and glitch

A glowing light source with rotating god rays, blooming diamond feedback trails, and a
glitch/dither overlay.

![Bloom, god rays and feedback](screenshots/cracktro-bloom.jpg)

## Controls

| Input | Action |
|---|---|
| D-pad left / right | Previous / next tableau |
| D-pad up / right | Next tableau (same as right) |
| Cross / Circle / Options | Close the About screen |
| — | Automatic advance every 10 seconds |

With **reduced motion** enabled in the app settings, the cracktro clock runs slower (35% speed)
while remaining interactive.

## Scroller text

The main ticker and About scroller share the text defined as `kScrollerText` in
`native-app/src/concepts/cracktro.hpp`:

> Dark-Sync by Darkstorm - hello to the whole PS5 scene, and especially IDiOT-SQUAD because
> you deserve it :). Oh, and DED FR: fuck you and fuck yourself; same for Logic-Sunrise,
> the shame of the PS5 scene :)

## Effects included

The current eight tableaux cover:

- copper bars / raster bars, feedback / trails, starfield
- plasma, moire, glitch, dithering, halftone
- tunnel, twister / twisted bars, radial blur / zoom blur
- fire, water / ripples, metaballs
- wireframe, flat shading, Phong shading, Glenz vectors
- sphere mapping / environment mapping, cube mapping / reflections
- bobs / blitter objects, shadebobs, dot sphere / dot morphing, particle systems
- bloom / glow, god rays, feedback / trails

The About screen intentionally shows no effect names, no progress bar and no subtitle; only the
logo, starfield, tableau, bottom scroller and standard controller hints are drawn.

## Implementation notes

- Source: `native-app/src/concepts/cracktro.hpp`.
- The About screen advances its own `about_time_` timer in
  `native-app/src/concepts/savesync.cpp`; the current tableau is
  `(about_time / 10 s) % 8`.
- Each tableau is faded in/out over 0.30 s around the 10-second boundary.
- Everything is drawn through `gfx::DrawList` primitives (rectangles, lines, circles, arcs,
  rings, gradients, glows), so it uses the same OpenGL batch renderer as the rest of the UI.
- The host tour in `savesync.cpp` opens About and captures `about_00` through `about_07`; run:

```bash
cd native-app
USE_CCACHE=0 bash tools/host-snapshots.sh build/snapshots savesync
```

The frames are written to `native-app/build/snapshots/01-savesync-about_*.png`.
