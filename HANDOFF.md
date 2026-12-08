# Handoff: building the neQsim desktop app

Written 2026-12-08 for the next Claude session picking up this work. Delete
this file once the work is finished and committed.

## Where things stand

- **Branch:** `desktop-app`, created from `simd-and-annealing` (commit 7a51ab3).
- **Committed:** 40aa9ee (engine readiness) and the commit that adds this
  file (app core + `neqsim` command line). The working tree was clean at
  handoff.
- The user approved the plan in the proposal doc and asked for the whole
  thing to be built:
  https://claude.ai/artifact/XS9U6ALrZpSz9TnHtwKrkm ("neQsim front end:
  proposal", a Claude Doc). Read it first: it is the spec.
- Summary of the plan: a native C++ / Qt 6 Widgets desktop app plus a
  `neqsim` command-line tool, both over one C++ application core. Each
  experiment is a `.nqs` text file (OpenQASM 3 gate syntax plus neQsim
  sections), kept in sync with a visual editor. Installers: `.dmg`,
  `.msi`, `.deb`/`.rpm`/AppImage via CMake + CPack. **No Python, no
  Qiskit.** The app is for the user's own research team.

## User preferences (follow these)

- Google C++ style; full English words in names, never abbreviations
  (`index`, not `idx`).
- Every header goes in `include/` (app core: `include/app/`, tests:
  `include/testing/`). Header guards use `NEQSIM_`. Nothing may reference
  "final project".
- Tests: one program per area in `src/tests/<area>/main.cc`; `make test`
  runs them all. Never go back to one big test file.
- Commit only when asked, on a branch, with the attribution lines the
  session gives. Don't add Python or Qiskit dependencies.
- Exceptions: Google style forbids them, but the approved plan replaces
  `abort()` with them. `QUANTUM_CHECK` now throws `quantum::Error`; this
  is the library's only use of exceptions (documented in `common.h`).

## Done in this session (all verified)

### Phase 1: engine readiness (engine side done; CMake not started)

- `QUANTUM_CHECK` throws `quantum::Error` (with `message()` and
  `location()`) instead of aborting; comments updated from "Aborts" to
  "Throws Error".
- `QuantumSimulator` additions:
  - `seed()` (random seeds are now recorded)
  - `set_progress_callback()`
  - `set_cancel_flag(const std::atomic<bool>*)`; `RunStatus::kCancelled`
  - `set_converter_options()`, `CompiledPlan()`, `next_step_index()`
  - `operations()`, `initial_state_labels()`
- New `PauliSum` (`include/pauli_sum.h`): sparse observables with no
  dense matrix.
- Tests added in `tests/observables` and `tests/simulator`. All 9 test
  programs passed: 268 checks, release build.

### Phase 2: application core + command line (mostly done)

`src/app/` with headers in `include/app/`, namespace `neqsim`. The Makefile
links these into every program automatically.

| File | Purpose |
|---|---|
| `lexer` | Tokens; `;` or newline ends a statement; kets `\|0+1->`; comments `#`, `//`, `/* */` |
| `expression` | Complex-valued expression trees, `Environment` (with `Flatten()`), functions including `piecewise()` |
| `experiment.h` | Syntax tree types (`Experiment`, `Statement`, `ProblemSpec`, `AnnealSpec`, ...) |
| `parser` | `.nqs` and OpenQASM 2/3 (detected by a first statement `OPENQASM`); errors with line and column |
| `builder` | Experiment + sweep point → `BuiltExperiment` (simulator, the source line of every operation, problem, schedule, observables). Loops, `gate` definitions (multiplied into one matrix), `unitary` matrices, `ctrl @`/`inv @`, register broadcast, problem kinds ising/maxcut/qubo/partition/spinglass, edge and matrix files, anneal blocks |
| `analysis` | Bloch vectors, reduced density matrix, entanglement entropy, `PhaseInsensitiveDistance`, sampling, Wilson and bootstrap intervals, TTS99, approximation ratio, Lanczos low spectrum (up to 16 spins) |
| `estimate` | Pre-run cost: memory (refuses runs that won't fit), compiled steps, calibrated time, coarse-Trotter warning; `ApplyExecutionSettings` |
| `runner` | `RunExperiment` (sweeps, progress, cancel, per-point seeds), `AnalyzeFinishedRun` (for the GUI's step-through), `ComputeStatistics` (median + bootstrap CI over a sweep variable), `CheckConvergence` (anneal: 2× steps; circuit: scalar + no fusion, must agree to 1e-10) |
| `run_record` | Record folders: `experiment.nqs` copy, `record.json`, `results.csv`, `statistics.csv`, `counts.csv`, `probabilities.csv`; read, list, rerun support |
| `json` | Own JSON value, writer and parser (no external library) |
| `exporters` | Export to OpenQASM 3 (defines `rzz` and `iswap`; verified to round-trip exactly) and to flat `.nqs` |
| `self_test` | 7 analytic and brute-force checks; all pass |
| `build_info`, `platform` | Version, commit, flags; memory, CPU and OS name for Linux, macOS and Windows |

- **Command line:** `src/neqsim/main.cc` builds as `neqsim`. Commands:
  `run`, `check`, `convergence`, `rerun`, `export --qasm|--nqs`,
  `selftest`, `version`. Options: `--seed`, `--threads`, `--backend`,
  `--runs`, `--no-record`, `--csv`, `-o`, `-q`. Errors print
  compiler-style with a caret. Ctrl-C cancels cleanly.
- **Verified by hand** (`make MODE=release neqsim`, scratch files in the
  session scratchpad):
  - GHZ expectation values are correct.
  - A MaxCut sweep's success probability rises with T.
  - Spin-glass instance statistics work.
  - OpenQASM 2 Bell import works.
  - The convergence check gives correct verdicts.
  - `rerun` reproduces a record exactly (difference 0).
  - Exports round-trip exactly.
  - Error locations are correct.
  - The self-test passes 7/7.

## Language summary (`.nqs`, format version 1)

```
neqsim 1
qubits 3 init |0+1>            # or init zero|one|plus|minus|random; register is q
const theta = pi/4
gate bell a, b { h a; cx a, b }
unitary w = [[0, 1im], [1im, 0]]
circuit {
  h q[0]; cx q[0], q[1]        # OpenQASM 3 gate statements; ; or newline
  for i in [0:2] { rz(theta*i) q[i] }   # inclusive [start:end] or [start:step:end]
  ctrl @ inv @ s q[0], q[1]
  pause "label"
  expect 0.5 Z0 Z1 - X2        # non-collapsing, recorded mid-circuit
  measure q[0]                 # collapsing, mid-circuit
}
problem maxcut { edge 0, 1; edges "graph.txt" }   # also ising/qubo/partition/spinglass
anneal { time = T; steps = 200; trotter = 2; A(s) = 1 - s; B(s) = s; pause_every = 20 }
sweep T in [1, 5, 20]          # or [a:step:b]; sweep values are literals
observe Z0 Z1 + 0.5 X0         # on the final state (PauliSum)
measure q shots 1000           # sampled from the final state, no collapse
run { seed = 42; threads = auto; backend = simd; fusion = 5 }
report success_probability, tts99
statistics over instance
```

## Deviations from the proposal (tell the user)

1. **Run records use JSON + CSV, not HDF5.** `libhdf5-dev` isn't
   installed and the plan avoids extra dependencies.
2. **Plots: JKQtPlotter is not available offline.** The plan was a small
   QPainter plot widget of our own, exporting PDF (`QPdfWriter`) and SVG
   (`QSvgGenerator`, Qt6Svg is installed) plus pgfplots `.tex`.
3. **Sweeps rebuild the circuit for each point** rather than binding
   parameters at run time. Compiling costs about 0.3 s for 20k gates, and
   the results are the same.
4. **The Inspector shows the Hamiltonian as Unicode math, not rendered
   LaTeX.** Qt has no LaTeX renderer.

## Next steps, in order

1. **Write the two test programs for the app core.** I had drafted
   `src/tests/experiment/main.cc` (expressions, parser errors at
   line:column, loops/gates/unitaries/modifiers/kets, OpenQASM 2/3,
   problems and anneal, sweeps, export round trips) when the session was
   interrupted. It was **not** written to disk. Then
   `src/tests/analysis/main.cc`:
   - Bloch vectors and entropy (Bell = 1 bit)
   - Wilson interval for 5/10 → [0.2366, 0.7634]
   - Lanczos against the dense spectrum (`ToObservable` + driver, 5 spins)
   - Reproducible `RunExperiment` with a seed
   - Record write → read → rerun reproduces exactly
   - Convergence verdicts; the self-test passes

   Run `make MODE=release test`, and also the debug build (sanitizers).
2. **Top-level `CMakeLists.txt`, keeping the Makefile working:**
   - Library targets: engine + `src/app`.
   - Executables: `neqsim`, demos, benchmark, one per test directory,
     plus CTest.
   - `NEQSIM_CPU_TARGET` = native | x86-64-v3 | portable.
   - Define `NEQSIM_VERSION`, `NEQSIM_GIT_COMMIT`, `NEQSIM_BUILD_FLAGS`
     and `NEQSIM_CPU_TARGET` (read by `src/app/build_info.cc`).
   - OpenMP: on MSVC, set `OpenMP_RUNTIME_MSVC llvm`; on macOS, use
     libomp.
   - In `include/kernels_internal.h`, treat MSVC `/arch:AVX2` as FMA too.
   - Qt 6 is installed (`qt6-base-dev`, `qt6-svg-dev`, ninja); Qt 6.10.2.
3. **Desktop app** (phase 3). Put it in a top-level `gui/` so the Makefile
   ignores it, with headers in `include/gui/` and executable
   `neqsim-studio`.
   - Main window with Circuit, Annealing, Results and Compare tabs (see
     the wireframe in the doc).
   - Project panel (examples, experiments, runs).
   - Editor (`QPlainTextEdit` with line numbers, a syntax highlighter
     using `KeywordNames()`/`GateNames()`/`BuiltInFunctionNames()`,
     errors underlined from `Diagnostic`, completion).
   - Live diagram (paint from `BuiltExperiment` operations layered with
     `Converter::ScheduleLayers`; click selects; a gate palette drags in
     new lines; Delete removes a gate's line, via `origins`).
   - Inspector (gate matrix, unitarity and hermiticity).
   - Status bar (`CostEstimate::Summary()`, errors, run diagnostics).
   - Runs on a worker `QThread`: progress callback → signal; cancel flag.
     Step through pauses with `RunCircuit()`.
   - State views: amplitudes (`LargestAmplitudes`), probability
     histogram, Bloch spheres, entanglement entropy.
   - Results plots and export.
   - Convergence check dialog; Help menu: Self-test dialog, Cite
     (`CitationText()`), About (`BuildSummary()`).
4. **Annealing tab** (phase 4):
   - Problem table and graph view.
   - Schedule plot with draggable points that write
     `piecewise(s, ...)` into the file.
   - Live energy and ground-state probability at pauses.
   - Gap and overlap with `IsingLowSpectrum`.
   - Sweep plot with error bars.
5. **Packaging and polish** (phase 5):
   - CPack generators: DEB (testable here), RPM, DragNDrop, WIX; AppImage
     via linuxdeploy in CI.
   - `.github/workflows/build.yml` with a Linux / macOS / Windows matrix.
   - An `examples/` gallery: Bell, GHZ, Grover, phase estimation,
     Landau–Zener, MaxCut.
   - `docs/nqs_format.md` (the grammar spec) and `docs/user_guide.md`
     with three tutorials.
   - Update the README.
6. **Commit, when the user approves.** Suggested split for what's left:
   app-core tests and CMake; desktop app; packaging and docs.

## Useful commands

```sh
make MODE=release -j6 test          # all test programs (release)
make -j6 test                       # debug + sanitizers
make MODE=release -j6 neqsim        # command-line tool
./build/release/bin/neqsim selftest
./build/release/bin/neqsim run file.nqs --no-record
```
