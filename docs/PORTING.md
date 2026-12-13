# JYDGE Vita development notes

## Device checks

Start a new game with a test profile. Check the transition from menu music
to mission music in *The Dawn of Judgement*. Hold the right touch stick
through two reloads. Check that the road stays visible and earlier impact
marks remain when you change aim. Switch to the right stick and R, reload
with Square and check that Triangle triggers a melee attack. Pause with
Start, resume and verify that touch input brings back the virtual sticks.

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
