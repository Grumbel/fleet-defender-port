<!--
SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
SPDX-License-Identifier: GPL-3.0-or-later
-->

# Fleet Defender Gold assets and renderer

These findings come from the Steam F14GOLD files and a Scramble flight
under the Linux runtime. All multibyte fields are little endian. Offsets
in the tables are hexadecimal unless marked otherwise.

## Asset selection

The simulator opens loose DOS files. Scramble reads USAN01.WLD, the
carrier and its components, the Tomcat, stores, effects, MIG23EX and
ground objects. The loader reads 3DZ images into expanded memory and
decodes PCX pages separately. The order of model loads matters when
interpreting the object IDs in a trace.

* F14PD01.DAT contains 231 records of 52 bytes with a sequential word ID
  at +0, a short label at +2 and a DOS model name at +10 hex. Several
  records refer to the same 3DZ. These IDs are distinct from the
  simulator's per-flight model indices.
* 234 3DZ files contain 15,425 vertices and 12,627 sorting nodes.
  Their 64 distinct nonempty texture names all resolve. CLDWTR5.PCX
  is the remaining PCX. Pages are single-plane 8-bit RLE, 256 pixels
  wide, with 256 RGB triplets following a 0x0c marker at the end.
* In the observed F5 view, model IDs 14 through 17 (decimal) correspond
  to F14L09C, F14MNS1H, F14MPS1H and F14R09C. The halves share an
  origin. F14LT103 and F14RT103 are separate markings. F14SMLO3,
  F14SMC02, F14SMR01, F14SMM03 and F14SMX01 supply simpler geometry.

### Cockpit pictures

The fourteen CP*.PIC files include six directions for each seat and
two instrument sheets. Each file has two chunks with a two-byte tag
and a little-endian payload length. The M0 payload starts with first
and last palette indices, followed by six-bit RGB triples and padding
to an even length. Some files define only entries 0–94. X0 contains
width and height words (320×200), a maximum code width byte (11) and
the compressed pixel stream.

[The decoder](../src/cockpit.cpp) reads LZW codes least significant
bit first. Literals occupy 0–255. The first dictionary entry is 257.
The width grows from 9 to 10 and 11 bits when the next available
index reaches 512 and 1,024. The table restarts at 2,048 without a
clear code. In the decompressed bytes, 0x90 followed by a nonzero
count repeats the preceding pixel to that total length. A zero
count escapes a literal 0x90. Runs can cross row boundaries.

### World files

INDIA09, KOR04, MEDN01, NCN01 and USAN01 each occupy 862,992 bytes.
The DOS reads split the 13 large banks into 32 KiB transfers.

| Offset | Bytes (decimal) | Observations |
| --- | ---: | --- |
| 00000 | 768 | 256 RGB triples in VGA DAC range 0–63 |
| 00300 | 65536 | 256×256 unsigned elevation samples |
| 10300 | 65536 | 256×256 base tile IDs, 0xff skips land |
| 20300 | 65536 | Third bank, shared by some theatres |
| 30300 | 655360 | Ten indexed 256×256 terrain pages |
| d0300 | 9216 | 1,536 triples of signed words, likely model index and two local coordinates |
| d2700 | 400 | Small tables, meaning unresolved |
| d2890 | 640 | 32 slots of 20 bytes for model filenames |

The first word of each triple is -1 or 0–15, consistent with the named
slots for buildings, runway pieces, SAMs and the tower. The other words
are within 0–127. The grouping and placement rules remain unresolved.

In Scramble the game copies the 13 banks verbatim into expanded memory.
At linear 089c7 the simulator builds a 16×16 grid of 34-byte records
around the cell in DS:[c61c] and DS:[c976]. Each coordinate wraps at
256 and the map offset is y × 256 + x. The first word of each record
is eight times the elevation byte. Adjacent samples are 1,024 units
apart. At 08afc the game reads the second bank and prepares tile
records in the upper half of the same scratch segment. Each base ID
0–79 selects bank 3 + floor(ID / 16). The low four bits select a
64×64 square in row-major order. Index zero exposes the sea below.
The [viewer](../src/viewer.cpp) uses this base grid independently of
the game. It omits the close-range subdivisions and object placements.

## 3DZ layout

| Offset | Type | Field |
| --- | --- | --- |
| 00 | u16 | bounding radius |
| 02 | char[14] | PCX filename or empty |
| 10 | u16 G | transform count including identity |
| 12 | u16 V | vertex count |
| 14 | u16 N | plane and command list count |
| 16 | (G-1) × 8 | axis byte, state slot byte, signed xyz origin words |
| next | N × 12 | signed xyz normal words, signed 32-bit constant, flags word |
| next | u16 | root node |
| next | N × 2 | byte child indices, 0xff ends a branch |
| next | V × 8 | signed local xyz words and packed flags word |
| next | N × 2 | absolute byte offsets to command streams |
| next | variable | one 0xff-terminated stream per node |

Normals use a scale of 16384. Plane flags select the transform in the
low 15 bits. Bit 15 enables drawing from the back. The vertex flags use
the low **four** bits for the transform. A nonzero upper 12-bit value
selects three consecutive displacement words in object state, added
before rotation. This occurs on carrier wires. Joint vertices are already
relative to their origins. Rotate locally and then add the origin. Axis
0 selects heading, 1 pitch and 2 roll. A full turn spans 65536 units.
For example, the left and right wings read opposite angles from slot 14
of their respective state arrays.

### Drawing commands

All operands below are bytes. A prefix of 0x80 through 0xfe followed by
a value gates just the next command on the low byte of the state word
indexed by the low seven bits. The same node can issue several commands.

| Op | Operands | Count | Interpretation |
| --- | --- | ---: | --- |
| 0 | vertex, color | 923 | point |
| 1 | vertex, vertex, color | 1365 | line |
| 2 | slot, vertex | 24 | nested object at anchor |
| 3 | n, n vertices, color | 4008 | flat polygon |
| 4 | n, n pairs of vertex and color | 2743 | interpolated palette indices |
| 5 | n, n triples of vertex/u/v, bias, color | 6538 | textured polygon |
| 6 | same as 5 | 388 | masked texture |

Keep UVs and colors on corners. Shared vertices have different attributes
across polygons. Texture coordinates are byte texel addresses. The span
writer adds a signed bias to the sampled palette index, wrapping at 256.
The masked path skips zero texels before addition. Op 5 has a fallback
color when texturing is disabled. Op 6 can be skipped entirely.

Op 2 indexes a 24-byte object array relative to the parent. The renderer
limits nesting to one level. The detailed Tomcat's slots 13 and 14 place
the two squadron markings. Slots 1–12 are store positions. The object
array determines the loadout at runtime.

## From the simulator to a native draw list

These are **linear guest addresses** for Steam F14.EXE loaded at 0x5100.
For this build the MZ header occupies 0x5400 bytes. The interpreter at
0x60eb is at file offset 0x63eb. Recheck the signature if the load
address, runtime or game version changes.

| Address | Observed operation |
| --- | --- |
| 612c | Begin object, resolve model handle and set active context at DS:[69be] |
| 5b2f | Test visibility using the model radius |
| 570a | Prepare transforms, translations and local eye positions |
| 5992 | Test each plane against the eye for that transform |
| 8004, 7f8a | Walk the sorting tree and emit ordered node bytes |
| 5afb | Clear validity flags in the transformed vertex cache |
| 60eb | Walk the ordered bytes and fetch command streams |
| 5bed, 5c02, 5d49 | Dispatch commands, evaluate conditions, draw attachments |
| 7e9c | Lazily transform and project a vertex into a 32-byte cache entry |
| 7667, 7693, 7708 | Masked and opaque texture span loops |

The active context is a near pointer. Far pointers at +00, +04, +08
and +0c address the raw model, stream offsets, vertices and transformed
vertices. The object array is at +14, translations start at +16 (12
bytes per group), and +52 and +54 point to matrices and state. Ordered
node IDs start at +58 and end with 0xff. Local eyes at +158 are signed
word triples. Matrix pairs start at +176 with a stride of 0x24.
The transform at 0x23d8a multiplies xyz by signed matrix columns using
32-bit accumulators.

For each node, front means dot(eye, normal) ≥ -constant. DS:[006e] equal
to 1 uses the stored constant. Other values shift it right arithmetically
before negation. On the front visit child 1, emit the node, then visit
child 0. On the back visit child 0, emit only if two-sided, then visit
child 1. This ordering also handles attached objects and coplanar details.

## Live flight views

[FlightCapture](../src/flight.cpp) observes the simulator in F14.EXE when
`--opengl` is active. The hooks read the guest without changing its code,
its model buffers or its VGA output. They require the Steam load address
and check the draw and presentation code signatures. An unsupported
viewport or an unrecognized draw falls back to VGA.

| Linear address | Capture event |
| --- | --- |
| 1e28d | Save the displayed VGA page and palette before camera setup |
| d5ec | Start a new view. DS:[1c84] and DS:[1c86] give its width and height |
| 8110, 8262 | Capture full and reduced detail cloud and water rows |
| 1eee2 | Read roll coefficients before the scratch page is rotated |
| d66a | Save the sky and sea as the fallback background |
| 99eb | Resolve the WLD file from the tile bank in EMS |
| 87ae, 8924 | Read a terrain polygon just before the rasterizer call |
| d6da | Record the result of the DOS terrain pass |
| 60eb | Match the resident model, capture its current instance and check its traversal |
| 61b1 | Complete a model, including its nested calls, before its vertex cache is released |
| 1f58c, 17862 | Begin the forward HUD and check its result at the far return |
| b247, b22b | Read clipped line endpoints and individual points |
| b1b4, b149 | Read HUD labels and sprites |
| 44bfb | Read the attitude display background at the port clear |
| 44d0a, 44d84, 44dfe | Capture the two moving cues and the horizon polygon |
| 44e06 | Save the filled attitude page before adding markings |
| 212b7, 219b6 | Capture the compass and labels before palette translation |
| 42027, 1a3ce, 41201 | Start the warning, radar and tactical displays |
| 1a848, 1a8e9 | Record each ring and the range of dots drawn |
| 1f4c2 | Sample a row of a tactical contact symbol |
| 19b82 | Check a completed instrument at the display dispatcher |
| 24290 | Apply cockpit window and instrument copy masks in presentation order |
| 1e2cb | Publish the completed frame after the simulator copies the view to VGA |

The host matches the entire model image in EMS against candidate disk
files with the same 22-byte header. Runtime handles vary with load order.
For every object the host reads the state words, local viewpoints and
combined camera matrices. The slot of a nested call follows from the
difference between child and parent object pointers divided by 24. When
the parent returns, the native traversal inserts each child at its op 2
command. This preserves the order of the body, stores and markings even
when some slots are empty.

### Flight timing

The loop at 40eab waits for the timer at 6e151 to advance by at least
DS:[51e4] ticks. In Scramble this is two 60 Hz ticks. Raising the CPU
budget helps complex views reach 30 scenes per second. Beyond that
the guest spends more time waiting. The emulator charges whole idle
iterations up to the next hardware deadline. It also recognizes the
VGA retrace poll at 241f3 and stops skipping before the retrace edge.

In adaptive mode the host measures guest and presentation work over
half a simulated second. The budget varies between 18,000 and 108,000
approximate instructions per millisecond. The host checks for new
frames at the VGA refresh rate. It skips redundant swaps when the
scene, palette, display pixels and window size are unchanged.

### Sky, water and land

The game samples 128×128 quadrants of CLDWTR5.PCX from the segment
at DS:[2af2]. It modifies the water quadrant in memory, so the GPU
receives the live page. Each call supplies a starting UV pair and two
signed increments in 8.8 fixed point. Each scratch column advances by
twice the increments. The reduced detail loop advances twice as far
and duplicates the sample. The optional 256-byte table translates
palette indices by row. Full detail with translation processes groups
of four columns. Other loops process groups of eight. Any remainder
retains its previous contents. The verification path checks these samples
before the game rotates the scratch page at DS:[1ea2] into the view.

The native path inverts the rotation to draw one strip per sampled
row. The scratch center is (floor(pitch / 2), 152). The sampler starts
at 152 minus the radius at 1e64e and includes 152 plus the radius at
1e761. A steep bank can reach radius 152, covering rows 0 through 304.
The screen center comes from the active view. The scratch page has
half the horizontal sampling rate of VGA. OpenGL extends each sampled
row across its full pitch, including any tail skipped by the DOS loop.

The texture step per column changes with distance from the horizon.
Interpolating corner UVs over two triangles gives a visible zigzag
across each strip. Instead, interpolate the center UV, column offset
and step separately and evaluate their product in the fragment shader.
Unwrap adjacent center coordinates with a 128-texel repeat. For
bilinear filtering, wrap each of the four samples within its quadrant
and apply the row translation and VGA palette before blending the
colors. Solid sky colors and unsampled rows come from the VGA fallback.

When DS:[2b00] is set, the game omits the ground mesh. Otherwise it
maps the WLD banks at e0000 and selects terrain faces in painter order.
Each face supplies three or four far pointers to transformed vertices.
The first three doublewords are camera coordinates in Q14, and the
words at +18 and +1a are texture coordinates. The host checks each
resident atlas against the decoded WLD data. Mode 6 uses a zero mask
and the high byte of the draw mode gives the signed palette bias.
The GPU samples per fragment, so the DOS paired pixels, polygon edges
and distant textures can differ. The simulator still selects detail
levels, transforms the grid and determines which faces to draw.

### Projection and comparison

The matrix at context +52 points to signed Q14 columns spaced six
bytes apart. Translation at +16 contains three signed 32-bit values per
group in the same fixed-point units. The vertical scale is already in
the matrix. The clip rectangle starts at DS:[010a]. The projection at
0x6c2f divides camera x and y by the arithmetic shift of z by eight bits,
then adds the center at DS:[011a] and DS:[011c]. The near threshold is
the signed doubleword at DS:[0046]. In the observed chase view the center
is (160, 85) and the near threshold is eight model units.

The optional Steam test in [machine.cpp](../tests/machine.cpp) compares
native tree order with the guest list including its terminator. At the
end of each draw it checks camera coordinates in the 32-byte vertex
cache entries with flag 0x40. For flag 0x1000 it also verifies the
integer projections at +0c and +10. An F5 sample had 18 draws covering
nine distinct files and 599 projected vertices. The GPU uses continuous
homogeneous projection to retain detail at higher resolutions.

### Cockpit views and masks

DS:[ae94] selects the view and DS:[1c76] selects the seat. The clip
rectangle is still being set up at d5ec. Read the projection center
at 1eee2 and check the completed viewport at d66a. The fixed cockpit
views use (160, 56). F6 and F8 use (160, 100) and 199 rows. When a
radio message reserves the bottom eight rows, DS:[1c86] drops to 192
while the projection and clip rectangle stay unchanged.

| View | Keypad | Pilot picture and rows | Rear picture and rows |
| --- | --- | --- | --- |
| 0 | 5 | CPFTP1, 150 | CPBTP1, 139 |
| 1 | 4 | CPFLT1, 110 | CPBLT1, 110 |
| 2 | 6 | CPFRT1, 110 | CPBRT1, 110 |
| 3 | 2 | CPFDN1, 50 | CPBDN1, tactical display with no outside opening |
| 4 | 1 | CPFBR1, 162 | CPBBL1, 140 |
| 5 | 3 | CPFBL1, 162 | CPBBR1, 140 |

The routine at 24290 copies selected spans from the offscreen page to
VGA. Its far pointer addresses four words giving x, y, width and height.
Each row contains pairs of words giving the number of pixels to skip
and the number to copy. Bit 15 of the count ends the row, as does a
zero count. Masks may extend below the active 3D viewport.

During presentation the list at offset 10d0 describes the primary
opening. The pilot's downward view uses 9970 and ce7c for its two
corners. Subsequent instrument copies remove spans from the opening.
The original PIC's index zero covers both glass and instruments, so
using color alone would also expose scenery through the displays.
The forward pilot view leaves 25,034 pixels of outside coverage in
the observed Scramble frame.

### Pilot HUD and needles

The forward HUD draws into the flight page. The padlock camera calls
the same routine with a different return address and rotates a separate
page, so it keeps the VGA overlay. The line driver receives clipped
endpoints in AX, BX, CX and DX. The far jump at b247 gives the driver
segment. Its data at 19b0 holds the destination segment, followed by
the X and Y origin. The ink byte is at 19ba. The capture accepts direct
stores (opcode 88 at 19bc) to the current flight page.

Labels and sprites take a drawing context, signed X and Y and a source
word on the stack. The context gives the page, origin and inclusive
local limits. Labels use a string offset in DS and the font number at
context offset 10 hex. The flight-path marker uses a sprite segment.

* The font directory starts at offset 0630 in the segment at driver
  offset 19b8. A count precedes one word offset per font, numbered
  from one. The eight bytes before each bitmap include the first and
  last character, bytes per glyph row, width, height and spacing. A
  zero width selects the table of individual widths before the header.
  The observed fonts store one byte per character across each row,
  high bit first. String bytes 80 through fe change the ink and ff
  restores the original color.
* The sprite begins with width and height words. Each row gives the
  number of bytes and the leading skip in pixels, both words, followed
  by palette indices. Zero is transparent.

[The HUD decoder](../src/hud.cpp) replays the commands over a snapshot
of the flight page. It walks lines in increasing Y to match the VGA
driver's rounding. Only an exact match across the active viewport
enables the OpenGL HUD. A mismatch preserves the software overlay
and fails the optional Steam verification test. The first sampled F1
frame changes 431 pixels with 22 characters and one sprite.

Four gauge draws return to 190dc, 1920e, 18358 and 18ffc. Before the
driver draws each needle, the host saves the dial indices underneath.
It restores them only if every needle pixel still has the expected
color at presentation time. OpenGL draws the needles and HUD lines as
quads with antialiased edges. Text and sprite runs retain square edges.
The cockpit mask and subsequent software graphics clip the HUD.

### Pilot attitude display

The display dispatcher at 19aa9 selects the instrument port through
DS:[8994]. The attitude routine at 44b0e clears that port and draws
three quadrilaterals. It divides signed pitch at DS:[247c] by 182 to
offset the horizon and rotates the vertices using roll at DS:[247e].
Each polygon call passes the port, vertex count, offset of the signed
X and Y pairs and ink. The host adds the port origin to the rotated
points. OpenGL interpolates four signed edge functions over each
polygon's bounding rectangle to antialias the edges at window resolution.

The host snapshots the filled page before the lines, points and labels.
It replays these markings with the HUD decoder and compares the resulting
page byte for byte with the simulator. A mismatch keeps the VGA display.
The optional ring uses the point plotter at 1a848. After checking its
dots, OpenGL draws an ellipse with the same seven-eighths vertical
scale. The observed radius is 14 VGA pixels.

The copy list at offset 917c clips the display to the bezel. The forward
view starts at (119, 138). At 175a2 the simulator checks DS:[363e] and
selects 54 rows (4,345 pixels) when the bottom strip is reserved or
57 rows (4,561 pixels) otherwise. Looking down moves the origin to
(119, 27). Only pixels still matching the completed display receive
the attitude layer, so later messages stay visible.

### Navigation and radar displays

Each display has a separate copy list and a snapshot of the page before
its markings. The host checks a replay of the commands against the
completed DOS page. If they differ, that display keeps its VGA image.
Only the last draw before the masked copy matters during view changes.
The following counts come from the Scramble integration test.

| Display | Copy list offset | Visible pixels | Captured content |
| --- | --- | ---: | --- |
| Pilot navigation | 0000 | 4,870 | Compass dots, pointer and labels |
| Pilot warning scope | 8d0a | 1,034 | Four rings, crosshairs and marks |
| Rear radar | 3706 | 4,337 | Sweep, contacts and tracking ring |
| Rear tactical | 9a74 | 11,286 | Contact symbols, points and selection box |

The compass bypasses the point driver. At 209a7 the game reflects a
pair of offsets around the center. The loops at 2133c and 213e8 rotate
the outer and inner ticks into four quadrants, scaling Y by 7/8 after
rotation. The routine at 243f5 maps the visible pixels through the
256-byte table at SS:[2e3a]. The host translates both the background
and the captured ink. The Steam test compares the translated indices
with the page when the blitter copies the instrument.

The ring routine draws individual points. The host keeps these for
verification and substitutes a smooth ellipse at the same position in
the draw order for each solid ring. Dashed rings keep their dots.
The tactical blitter supplies a source segment, a row base and one
16-bit displacement per column. Source offsets wrap within the segment.
A key of ffff copies every index. Otherwise the low byte specifies
the transparent color. The tactical view has no outside opening, so
the renderer can present a verified display on its own.

### Compositing and color

The host can refresh during a camera change or partway through the
simulator's copy to VGA. From 1e28d until 1e2cb it pairs the last
completed scene with the VGA pixels and palette saved before camera
setup. This prevents a page clear or a partially copied model from
being mistaken for a software overlay. Outside this interval the host
reads the live display.

The offscreen page segment is DS:[1ea0]. DS:[c978] holds the far pointer
to the active model destination. The host saves the background for
the active view after the sky pass and tracks software writes between
the native terrain, model and HUD draws. Pixels that changed after the
last captured draw stay on top, as does the external view's status strip.
The comparison uses displayed colors, so a later write of the same
color cannot be distinguished. Interleaved software effects may also
have different occlusion at model edges.

The GPU draws scenery and models in submission order into an RGBA16F
texture, using the guest sorting trees without a depth test. Red stores
the palette index plus one, with zero reserved for uncovered pixels.
A negative sign indicates filtered clouds or water. These pixels carry
RGB in the other three channels and retain the nearest translated
index for canopy tinting. The final pass applies the live VGA palette
to indexed pixels. A palette change invalidates cached filtered colors.

The raster texture's alpha channel
selects native scenery, a masked display, indexed cockpit art or opaque
VGA. Masked pixels carry a display number in the green channel so
geometry cannot cross into a neighboring opening. Outside the window,
a matching PIC pixel uses the live palette. Changes from
the panel artwork retain the simulator's color except where a verified
needle restores the dial face.

* DS:[2b3a] points to the color words for flat fills, points, lines and
  texture fallback. High byte 0xff selects a solid color. The span loop
  at 0x7280 alternates a pair of indices for patterned fills.
* High byte 0xfa invokes the destination translation loop at 0x7176.
  The canopy uses this to tint what has already been drawn. The OpenGL
  pass snapshots the underlying indices and uses the table referenced
  by DS:[0284].
* DS:[007e] and DS:[0080] govern texturing and masked details. OpenGL
  uses the original PCX texel indices and the dynamic palette.

The live path still runs both rasterizers. Instrument backgrounds and
warning lights still use VGA. The optional Steam test banks
the camera 45 degrees over cell (30, 42) in USAN01. It checks the last
sky row and compares 256 heights and 225 tile IDs with the guest scratch
grid.

## OpenGL reference viewer

[scene.cpp](../src/scene.cpp) constructs a draw list from the decoded
model. It transforms joint-local coordinates into model space and the
camera into each joint's local space. The assembled preview uses the
four detailed Tomcat parts, a fixed selection of stores and slot 14
angles of zero or ±48 degrees. The camera, joint math and loadout are
independent of the running simulator.

[renderer.cpp](../src/renderer.cpp) uploads the indexed pages as an
R8UI array, zero-padded to 256 rows, with a separate RGB palette per
layer. Geometry without a texture uses the first loaded palette.
The fragment shader applies masking and index bias before palette
lookup. This preserves the source texels for later lighting and palette
changes. The offscreen test exercises these operations with synthetic
pages and checks the resulting pixel.

The preview uses a depth buffer across parts, perspective-correct
interpolation and triangle fans for polygons. Concave faces and
coplanar details can differ from the original scanline rasterizer.
PCX palettes do not reproduce the runtime VGA palette, lighting,
weather or night effects. No guest code runs in the viewer.
