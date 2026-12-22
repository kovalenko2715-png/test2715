# Visual Effects performance

The budget of [VFX](../specs/VFX-visual-effects.md) R54 and AC13: `vfx_ref_20`, what it measures,
and how its figures are produced. R54 makes the first figures recorded the budget; none are
recorded yet.

## `vfx_ref_20`

- **Content**: 20 instances of the two reference effects (D16), 10 of
  `tools/fixtures/vfx/reference_slash.vfx` and 10 of `tools/fixtures/vfx/reference_blast.vfx`, each
  with its Sparks Particles layer, in one scene. Their start times are spread evenly over each
  effect's duration (1.5 s and 2.2 s) so that every phase (anticipation, impact, fade) is live in
  every frame. All are Live (R37), in view, looping, with Screen Effects on.
- **CPU evaluation**: the wall time of one frame of the Visual Effect system for all 20: each
  instance's clock, `vfx::evaluate` of its layers, marker crossings and the Screen requests,
  median of the frames of a steady run.
- **Draw preparation**: the wall time of turning those frames into draws for one view: the ribbon
  windows, the per-layer uniforms and ramp rows, the particle emitters' render preparation and the
  screen pass's collection.
- **Allocations**: heap allocations of the steady-state frames, which AC12 sets at 0.
- **Draws**: the draw calls the 20 instances add to the frame (R50: one per Mesh, Ribbon and
  Particles layer), as information.
- **Platforms**: desktop (the benchmark server of [particles.md](particles.md)), web (a Release
  wasm build) and one Android device, as R54 lists.

## How it is measured

`je-bench-vfx` (`engine/tests/core/bench/VfxBench.cpp`, built next to the core tests when the `vfx`
module is on) builds the 20 instances through `vfx::VfxEffectAsset::fromDocument` and
`vfx::VfxInstance`, runs 180 frames to the steady state, then steps all 20 by 1/60 s per frame. It
needs no GPU: `VfxInstance::update` prepares the draws on the CPU, and the GPU objects are made by
a draw, which the bench never issues. `tools/perf/check_bench.py` reads its JSON; the only budget
in `tools/perf/bench-thresholds.json` is AC12's 0 allocations until R54's first figures are recorded.

```sh
cmake --build build/linux/core-tests --target je-bench-vfx
build/linux/core-tests/tests/core/je-bench-vfx --count-allocs --json vfx.json [--frames N]
python3 tools/perf/check_bench.py vfx.json
```

| Metric | Row |
|---|---|
| `vfx_ref_20_update_mean_ms`, `vfx_ref_20_update_median_ms`, `vfx_ref_20_update_p95_ms` | one frame of `VfxInstance::update` for the 20: the clock, the evaluation, markers, the Screen requests, the emitters and the draw preparation |
| `vfx_ref_20_evaluate_mean_ms`, `vfx_ref_20_evaluate_p95_ms` | CPU evaluation: `vfx::evaluate` alone for the 20 at the same times |
| `vfx_ref_20_prepare_mean_ms` | draw preparation: the update's mean less the evaluation's |
| `steady_state_allocations` | heap allocations of the measured frames again (`--count-allocs`, Linux) |
| `vfx_ref_20_particles`, `vfx_ref_20_live_layers` | live particles and layers after the warm-up, as information |

The draw calls the 20 add are counted by a frame, not by this bench: `VfxInstanceGpu.DrawCounts`
holds the per-layer counts (R50).

## Results

Desktop: a Namespace cloud instance, AMD EPYC, 8 vCPU / 16 GB (KVM), Linux x64, the core-tests
build (RelWithDebInfo, GCC), `--count-allocs`, 600 frames at 60 Hz after the warm-up, on
2026-12-02 at commit `ed204335db` of the Visual Effects branch; three runs, the median shown (the
range in brackets). It is not the benchmark server of [particles.md](particles.md), which was not
reachable for these runs. At the steady state the 20 instances hold 1,197 live particles and 43
live layers.

| Metric | Desktop | Web | Android | Budget |
|---|---|---|---|---|
| `vfx_ref_20_update_mean_ms` | 0.196 ms (0.192-0.202) | not measured yet | not measured yet | the first figures (R54) |
| `vfx_ref_20_update_median_ms` | 0.193 ms (0.187-0.199) | not measured yet | not measured yet | information |
| `vfx_ref_20_update_p95_ms` | 0.240 ms (0.232-0.255) | not measured yet | not measured yet | the first figures (R54) |
| `vfx_ref_20_evaluate_mean_ms` (CPU evaluation) | 0.010 ms (0.010-0.011) | not measured yet | not measured yet | the first figures (R54) |
| `vfx_ref_20_prepare_mean_ms` (draw preparation) | 0.186 ms (0.182-0.192) | not measured yet | not measured yet | the first figures (R54) |
| `steady_state_allocations` | 0 (all three runs) | not measured yet | not measured yet | 0 (AC12) |
| Draw calls added | not measured by this bench | not measured yet | not measured yet | information |

These are the first desktop figures. `tools/perf/bench-thresholds.json` still gates only the
allocations: turning the figures into time budgets is left to a run on the benchmark server, whose
timings the particle budgets are judged by.

## Not measured yet

The desktop rows come from `je-bench-vfx` above. The web and Android rows need a scene of the 20
instances in a test project run as the particle rows are (the `particles` test project in a web
build, its `[bench]` lines read by a `tools/perf/check_web_*.py`); that project is not written yet.

The cost figures the editor reports for an effect (`preview_vfx`, the Checks) are estimates from a
bench table, not these measurements (R97).

`docs/perf/particles.md`'s budgets still hold with Visual Effects merged (R54): its rows are
rerun by its own benchmark, not by this one.
