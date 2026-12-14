# JYDGE Vita development notes

## Device checks

Start a new game with a test profile. Check the transition from menu music
to mission music in *The Dawn of Judgement*. Hold the right touch stick
through two reloads. Check that the road stays visible and earlier impact
marks remain when you change aim. Switch to the right stick and R, reload
with Square and check that Triangle triggers a melee attack. Pause with
Start, resume and verify that touch input brings back the virtual sticks.

## Cyberware grid

Open the JYDGE tab, select the first cyberware slot and highlight Extra
Armor. Check the focus border and description while scrolling down to
the locked rows and back up. The background keeps all four blur passes.

The grid was CPU bound. [The UI hooks](../loader/ui.c) build unrotated
transforms directly and use NEON for general 4×4 matrix multiplication.
NX reserves 384 vertices per quad batch. Only the active vertices need
color conversion and uploading, even when NX submits the full buffer.
The loader checks the ARM functions before relying on their layouts.

On the devkit at 960×544, a diagnostic build averaged 48.5 ms per frame
with the original code and 27.9 ms with both changes on the same grid.
The following samples used the integrated hooks and measured the interval
between successive buffer swaps over 300 frames per test.

| Selection | Mean | Slowest frame | Mean FPS |
| --- | ---: | ---: | ---: |
| Extra Armor | 27.31 ms | 28.19 ms | 36.6 |
| Scrolling down and up with the D-pad | 28.00 ms | 30.35 ms | 35.7 |

## Display options and reflections

The loader checks for `10tons/JYDGE/profiles/index.xml` before the engine
creates it. On a fresh install it supplies the eight display defaults
through ProfileManager. To test persistence, change a setting, close
Display Options and relaunch with the same profile. The 30 FPS switch
sets vitaGL's swap interval to two vblanks. Switching it off restores one.

In *House Arrest*, check the grass in the bottom right corner at spawn.
With reflections on, NX draws the ground, switches to the reflection
target, then returns to the stage to draw the actors and scenery. GXM
normally discards depth between scenes, so distant geometry can show
through the grass as a solid orange patch. The loader stores depth when
the stage is cleared after `Stage::UpdateRenderTargets` and reloads it
when the same depth surface is reused in that frame. Test with bloom
both off (direct rendering) and on (offscreen rendering).

## Bloom

At 960×544 the Android renderer first scaled the scene **up** to
1270×720. Even low quality bloom used ten 15-tap Gaussian passes. The
[Vita bloom filter](../loader/bloom.c) skips that enlargement and builds
the two glow layers with four bilinear samples per pass. The normal
path extracts highlights as it downsamples. High quality retains NX's
separate half-resolution highlight pass. Both modes keep the original
additive composites. The approximation changes the shape and intensity
of individual halos, especially around small lights.

The Vita SDK tutorials *USSE Performance and Shader Optimizations* and
*Post processing* recommend computing offsets per vertex and giving
each texture read its own TEXCOORD. To check the fragment programs,
concatenate `samples` with `highlights` or `average` and compile with
`psp2cgc -profile sce_fp_psp2 -O3`. With SDK 3.5, `psp2shaderperf -stats`
reports four non-dependent reads, zero dependent reads and parallel
execution for both. The estimates are 10 cycles for highlight extraction
and 4 for averaging.

On the devkit, load *House Arrest* and leave the player by the car.
Compare the lights on the car and the pink flower bed. The measurements
below use elapsed time over groups of 60 swaps after the intro, with
full resolution, shadows, reflections and decals on, film grain off and
the 30 FPS cap disabled.

| Bloom at spawn | Frames | Mean frame time | Mean FPS |
| --- | ---: | ---: | ---: |
| Original normal | 180 | 54.69 ms | 18.3 |
| Vita normal | 420 | 29.44 ms | 34.0 |
| Vita high quality | 360 | 30.43 ms | 32.9 |

With normal bloom, a separate 180-frame sample while moving and firing
averaged 31.9 FPS. Of those frames, 22 took longer than 33.37 ms. The
pause screen still runs its own background blur and averaged 26.3 FPS.

## Persistent ground marks

The Vita build runs at 960×544 without MSAA. JYDGE initially draws the entire
ground into a texture (3120×2220 in the first mission). Later passes blend
only new decals into the same framebuffer. On Vita the new GXM scene loses
the previous color contents unless the renderer explicitly restores them.

[`loader/ground.c`](../loader/ground.c) projects the decal vertices into texture space and restores
the affected tiles with a point-sampled blit before the original draw.
The `sceGxmBeginScene` linker wrapper limits the color surface store to the
same rectangle, so the rest of the texture stays intact. This assumes
vitaGL's default FBO orientation and single-sample rendering.

In *House Arrest*, several groups of blood decals can land in consecutive
frames after an enemy dies. Clipping the color store alone still leaves a
2880×2820 GXM scene for each group. On linear BGR8 targets the wrapper
offsets a copy of the color surface to the first affected tile, keeps the
row stride and sets `SceGxmValidRegion` to the size of the patch. The blit
reads the original texture coordinates. Its destination and the decal
viewport move together so the marks stay in world space. Other formats
retain the original clipped store.

On the devkit, a test harness kept the player at the car in *House Arrest*
and triggered six enemy deaths, nearest first, about two seconds apart.
It recorded 48 consecutive frame intervals per death, starting with the
trigger frame, and printed the samples after each window. Decal patterns
varied between runs (53 batches before, 67 after).

| 288 frames per run | Store clip only | Local valid region |
|---|---:|---:|
| Median | 22.1 ms | 22.1 ms |
| 95th percentile | 77.9 ms | 23.5 ms |
| Slowest frame | 150.4 ms | 39.3 ms |
| Frames over 33.3 ms | 23 | 2 |
| Frames over 50 ms | 23 | 0 |

## Explosion performance

The first mission's barrel explosion can destroy a streetlight. In the
profiled scene the game marked two distant regions of the ground lighting
grid, then recalculated shadows across the whole rectangle between them.
[`loader/effects.c`](../loader/effects.c) keeps disjoint regions separate and uses the original
lighting code on each one in the same frame. Overlapping regions merge.
The loader uses the original combined update if it cannot track the regions.

Model point lighting runs on the CPU. The NEON path handles four vertices
at a time and finishes each surface with a scalar loop. The fire and gas
trail uses a larger interpolation step (0.125 instead of 0.05), so the
initial trails are less dense. The explosion flash, debris, smoke, fire
actors and persistent ground marks remain enabled. The loader checks the
ARM functions against the tested release before applying these changes.

For a repeatable comparison, start *The Dawn of Judgement* with a fresh
mission, trigger a barrel beside a lit streetlight and record frame times
through the first half-second. Test a second explosion at the same spot
separately. Once the lamp is gone, the second explosion misses the costly
lighting update. Use a fresh mission again when comparing builds.

### Devkit results

These are single observations from *The Dawn of Judgement* at 960×544.
Each build started with a fresh mission. A test harness placed an explosive
barrel at (1961, 1712, 0) and triggered it after 1.2 seconds. It repeated
the event at the same spot 5.24 seconds later. The first blast destroyed
a streetlight, so the second blast had less work to do.

The table shows the slowest frame in the first 500 ms after triggering
each barrel. Lower times are better.

| Scene | Original | Lighting changes only | Lighting and thinner trails |
| --- | ---: | ---: | ---: |
| Streetlight intact | 72.04 ms | 40.31 ms | 39.26 ms |
| Streetlight already destroyed | 40.32 ms | 36.47 ms | 35.03 ms |

The largest gain was in the worst frame. Mean frame time in the same window
went from 25.20 to 22.48 ms for the first explosion and from 21.68 to
21.85 ms for the second.

In a separate comparison, splitting the lighting update reduced its cost
from 32.91 to 0.73 ms. Two of 7,875 grid colors differed by at most two
levels per channel out of 255. The NEON point lighting test produced
matching colors across 75,402 vertex comparisons.
