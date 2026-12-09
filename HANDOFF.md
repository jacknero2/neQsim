# Handoff: neQsim Studio polish (2026-12-08)

For the next Claude session picking up this work. Delete this file once the
work below is finished and committed.

## Where things stand

- **Branch:** `desktop-app`. The last commits are c495775 (header move),
  a692577 (CMake build, packaging, app-core tests) and 59d2bf4 (neQsim
  Studio). Everything in this file is **uncommitted** work on top of
  59d2bf4. Run `git status` to see it.
- **Builds and tests pass:** `cmake --build build/cmake` (Release, Ninja,
  already configured), `ctest --test-dir build/cmake` (11/11), and
  `make test` (Makefile engine and app-core tests).
- The user installed `build/package/neqsim_1.0.0_amd64.deb` earlier. To
  give them the new version: `cmake --build build/package && (cd
  build/package && cpack)`, then `sudo apt install
  ./build/package/neqsim_1.0.0_amd64.deb` (the user runs sudo themselves).

## User preferences (follow these)

- Google C++ style. Use full English words in names, never abbreviations
  (`index`, not `idx`).
- Headers go in `include/` (`include/app`, `include/gui`,
  `include/simulator_backend`, `include/testing`). Sources go in `src/`
  (the GUI is in `src/studio`). Header guards start with `NEQSIM_`. Never
  mention "final project".
- Tests: one program per area in `src/tests/<area>/main.cc`. `make test`
  runs them all.
- No Python or Qiskit in the product. It is a desktop app for the user's
  research team.
- The user commits only when they ask, and wants commits split into
  logical chunks.
- The user writes short messages and reports bugs from screenshots. Answer
  their questions directly (they once had to ask twice what the gate
  palette was).

## Done in this session (uncommitted)

1. **Expand custom gates.** The builder records each call's parts
   (`OperationOrigin::parts` in `include/app/builder.h`, filled in
   `AddStatement`/`BuildCompositeGate` in `src/app/builder.cc`, with a test
   in `src/tests/experiment`). The circuit view draws them inside a dashed
   frame labelled with the gate's name. Toggle with *View > Expand custom
   gates* (Ctrl+E) or the checkbox above the diagram. The setting is kept
   in QSettings `view/expand_custom_gates`.
2. **Stepping without leaving the tab.** A `StateView` panel under the
   diagram (`stepped_state_`, in a vertical splitter) shows the state at
   each pause. `ShowPause` no longer switches to the State tab: it stays
   on Circuit or State, and switches to Circuit only from any other tab.
3. **Guided tour.** `include/gui/tour.h`, `src/studio/tour.cc`, with 13
   steps defined in `MainWindow::StartTour`. It starts on first launch
   (QSettings `tour/shown`), except in scripted or screenshot runs.
   *Help > Guided tour* starts it again.
4. **Reference manual (man-page style).** There are 39 pages in
   `docs/reference/` (sections 1 interface, 5 file format, 7 concepts).
   The page format is described in `docs/reference/README.md`. The pages
   are built in as Qt resources (`src/studio/CMakeLists.txt`) and shown by
   `ReferenceWindow` (`include/gui/reference.h`,
   `src/studio/reference.cc`): searchable, with matches highlighted,
   cross-reference links, and back/forward. F1 opens the page for the word
   under the editor cursor, or for the current tab.
5. **Layout fixes from the user's screenshots:**
   - Pause labels stack in rows instead of overlapping.
   - Small diagrams scale up to fill the space (up to 1.6×). The bar above
     the diagram has −, + and Fit.
   - The gate palette is drawn as gate boxes, exactly as tall as its rows
     need.
   - Results: the table is only as tall as its rows. A one-point run opens
     on Counts. The dropdowns fit their contents.
   - Plots: bars are at most 64 px wide. A single value gets a sensible
     axis range. Bar series get a filled legend swatch. The legend goes in
     the corner that hides the least data, or under the plot when it is too
     wide.
   - Inspector: matrices are aligned monospace text with text brackets and
     per-column widths. Angles also show as π multiples (−π/4).
   - Spectrum: the note sits under the button, full width. The Schedule
     legend explains blue A(s) (driver) and orange B(s) (problem).
   - Status bar labels can no longer widen the window.
6. **Logo** (`packaging/icons/neqsim-studio.svg`): the z axis no longer
   pokes out of the sphere, and the dashed equator is symmetric (18
   periods, offset 6). The PNG, ICO and ICNS files were regenerated with a
   small Qt renderer. To rebuild it: `render.cc` and `CMakeLists.txt` are
   in the old session's scratchpad, which may be gone; it is about 20 lines
   using QSvgRenderer. ICO and ICNS were written with Pillow from a 1024 px
   PNG.
7. **Docs:** `docs/user_guide.md` now mentions the tour, F1, Ctrl+E and the
   stepping panel.

8. **Fold loops** (done in the second session). The builder records each
   outermost circuit `for` loop's passes (`LoopInfo`, `BuiltExperiment::
   loops`, with a test). The circuit view draws only the first pass, in a
   purple frame labelled `for k in [1:2]  ×2` at the bottom, with an arrow
   over the top back to its start. Pauses inside the loop read `×n`; a
   pause right after the loop is drawn at the frame's edge. Operations of
   hidden passes map to the end of the first pass, so the stepping marker
   still works. It is on by default; toggle with the *Fold loops* checkbox
   or *View > Fold loops* (Ctrl+L), saved in QSettings `view/fold_loops`.
   Docs (`for.5`, `circuit.1`, `circuit.5`, `neqsim-studio.1`, the user
   guide) and the tour text are updated.

9. **Second session, continued** (all uncommitted, all tests pass):
   - **"Experiment" is now "program"** in everything the user sees: UI,
     CLI help, parser messages, docs, reference pages, packaging (MIME
     comment, Windows ProgID `neQsim.Program`, macOS UTI
     `org.neqsim.program`). Internal C++ names (`Experiment`,
     `experiment_text`, ...) are unchanged on purpose. Run records now
     write `program.nqs` and a `"program"` JSON key; `RunRecord::Program()`
     and `ProgramPath()` also read old records (`experiment.nqs`,
     `"experiment"`).
   - **Typeset math** with JKQTMathText, vendored in
     `third_party/jkqtmathtext` (LGPL 2.1, built by our own CMake file as a
     separate shared library, `libJKQTMathText`, installed next to the app;
     XITS fonts only, OFL). Helpers: `include/gui/math_text.h`
     (`RenderMath`, `MathImageHtml`, `SetMathLabel`, `LatexNumber`). Used
     for the Inspector (Hamiltonian in standard form, then couplings,
     fields and constant grouped by coefficient; anneal formulas; matrices
     up to 8 columns as pmatrix with grey zeros) and the Annealing tab's
     H_P line. Qt Xml is now a required Qt component. Plot labels and the
     schedule legend are not typeset yet.
   - **Start page** (`include/gui/start_page.h`): shown at startup after
     the first-run tour (QSettings `start/show`) and by File > New
     (Ctrl+N). New program (also Ctrl+Shift+N), new program from a QUBO,
     new folder, open file, open folder, recent files and folders, and
     examples. `ProjectPanel::SetFolder` lists an open folder.
   - **New program from a QUBO** (`include/gui/qubo_dialog.h`): matrix
     table (with paste), live preview of the QUBO, the substitution
     x_i = (1 − z_i)/2 (the codebase's convention: z = +1 is |0⟩ is x = 0),
     the typeset H_P, and a brute-force check (≤ 16 variables). It writes
     an explicit `problem ising { field/coupling/offset }` program.
   - **Layout:** the Results plot controls are on two rows and the dropdowns
     are sized sensibly, so the window's centre no longer crushes the side
     panels. The Project panel and the Inspector have minimum widths
     (150 and 240 px).
   - **Tour:** the highlight now follows its target on every resize or move
     of the target or any widget containing it (event filters), not on a
     timer.
   - **CLI:** `neqsim rerun runs/<record>/` with a trailing slash no longer
     nests the new record inside the old one.
   - New reference pages: `start.1`, `qubo.7`. The `.deb` builds and pulls
     in `libqt6xml6`; `libJKQTMathText.so` goes to `/usr/lib` (RUNPATH
     `$ORIGIN/../lib`).

10. **Third session** (uncommitted, all tests pass):
    - **Anneal stepping:** while stepping, an anneal without `pause_every`
      stops `BuildOptions::anneal_stops` times (toolbar "stops per anneal",
      default 10, QSettings `stepping/anneal_stops`). The anneal block in
      the diagram is one block drawing A(s) and B(s), stop ticks and a live
      progress marker labelled with the stop's exact "s = …". The Bloch
      view keeps a fading trail of each qubit's earlier vectors, and the
      panel under the diagram switches to it inside an anneal.
    - **Diagram:** square loop frames and arrows. The stepping marker label
      sits below everything drawn. While the file has errors, the last
      valid diagram stays, dimmed, under a banner naming the error.
    - **Tables:** sortable by heading click (`include/gui/table_sorting.h`:
      ascending, then descending, numeric aware); the Results and Compare
      rows keep their point/record through `kRowDataRole`.
    - **Inspector matrices** are drawn on an even grid
      (`MatrixImageHtml`) with compact entries (`CompactComplex`:
      4 significant digits, scientific outside [1e-3, 1e4), unit-size
      entries as e^(iθ) with a raised exponent). Matrices and formulas
      shrink to the Inspector's width, to at most 70%.
    - **Updates:** Help > Check for updates and a daily quiet check
      (`include/gui/update_checker.h`, `include/app/updates.h` with tests in
      `src/tests/updates`) against GitHub releases of
      `NEQSIM_UPDATE_REPOSITORY` (default jacknero2/neQsim, which answered
      404: private or no releases yet). Qt Network is now required.
    - **A scripted user review** found and fixed: the reference manual
      hanging on lines starting with a ket such as `|0>`; QTextCursor range
      warnings in an empty file; Run (F5) right after opening a file said
      "fix the errors" (it now waits for the file to be read); the
      minimum window width (1106 → 1004 px) and a crushed editor; the
      Inspector redrawing twice; cut-off headings; and more. The review
      tooling: `--action` gained `open:`, `text:`, `append:`, `tab:`,
      `subtab:`, `run`, `stop`, `undo`, `resize:`, `sort:<table>:<column>`,
      `close-dialog` and `shot:<file>` (see `main_window.h`).
    - **Examples after Lucas (2014):** `vertex_cover`, `clique`,
      `exact_cover`, `graph_coloring` and `tsp`, each verified by brute force
      (the QUBO minimum is exactly the intended answer) and by a run.

## Also worth doing

- **Commit** the work above in chunks, when the user asks:
  1. builder parts, expand mode and loop folding;
  2. stepping panel, tour and layout fixes;
  3. reference manual and F1;
  4. "experiment" renamed to "program" (UI, docs, records);
  5. JKQTMathText and typeset math;
  6. start page, folders and the QUBO dialog;
  7. logo.
- Untested: the JKQTMathText library on Windows (DLL next to the exe) and
  macOS (installed to Contents/Frameworks; check that macdeployqt or the
  rpath finds it).
- Check the tour's **dimming** on a real display. In offscreen screenshots
  only the orange highlight frame shows, not the dark overlay. That may
  just be how `grab()` renders it.
- Regenerate the docs screenshots in `docs/images/` (`studio_*.png`); they
  show the old UI. Screenshot mode: `QT_QPA_PLATFORM=offscreen
  XDG_CONFIG_HOME=<scratch> build/cmake/src/studio/neqsim-studio
  examples/<file>.nqs --size 1400x860 [--run] [--tab Results] [--action
  step|expand|fold|select:N|start-page|qubo|tour|tour-next|reference:<page or words>]
  --screenshot out.png`. Extra windows, such as the reference manual, are
  saved as `out-2.png`.
- Still pending from before:
  - The Windows and macOS installers and the CI workflow have never run.
  - `packaging/LICENSE.txt` and the deb maintainer are placeholders
    waiting on the user's choice.
