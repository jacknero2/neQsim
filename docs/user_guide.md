# neQsim Studio: user guide

neQsim Studio runs quantum circuits and quantum annealing on your own
computer, as an exact state-vector simulation (up to 28 qubits). You describe
a program in a short text file; the window shows what that file means as
you type (the circuit diagram, the Hamiltonian, what a run will cost) and,
after a run, the state, the results with their uncertainty, and the numbers
that tell you whether to trust them.

Install it from [installing.md](installing.md). The file format is in
[nqs_format.md](nqs_format.md); the reference manual (F1) has it too, with a
one-screen summary on its `nqs(5)` page.

The first time it opens, a **guided tour** walks through the window (*Help >
Guided tour* repeats it). After that it opens on a **start page** (also
*File > New*, Ctrl+N), like VS Code's: a new program, a new program from a
QUBO (converted to an Ising problem for you), a new or existing folder,
and recent files. **F1** opens the reference manual, a set of
searchable manual pages ([docs/reference](reference/)), at the page for the
word under the cursor.

![The main window](images/studio_circuit.png)

## The window

- **Editor** (left): the program file. Errors are underlined where they
  are, with the message on hover and in the status bar. Ctrl+Space
  completes keywords, gates and functions.
- **Circuit** tab: the circuit as it will run: each loop drawn once, framed,
  with an arrow back to its start (untick *Fold loops*, Ctrl+L, to unroll
  it), custom gates as boxes (tick *Expand custom gates*, Ctrl+E, to see the
  gates inside, framed with the gate's name), pauses as red lines, and an
  anneal as one block.
  Click a gate to see it in the Inspector and its line in the editor;
  putting the cursor on a line highlights the gates it makes. Gates are
  added by writing them in the file; select a gate and press Delete to
  remove its statement (Ctrl+Z undoes it).
- **Inspector** (right): the selected gate's matrix, with its unitarity
  checked (max |U†U − I|), or a summary of the program, including the
  problem Hamiltonian of an anneal.
- **Status bar**: the first problem in the file, then the cost of a run
  before you start it: qubits, memory, fused steps and an estimated time
  calibrated on this machine. A run that will not fit in memory is refused
  here, with the reason.
- **Project** panel: the example gallery, the programs in the open
  file's folder, and its saved runs.

Opening an example opens your own copy of it, in
`Documents/neQsim/Examples`: edit it, save it and keep a record of its runs
like any other file. (The gallery itself never changes; delete a copy to get
the original back.)

## Tutorial 1: watch entanglement happen (circuits and stepping)

Open **bell** from the Examples.

1. Press **F10** (*Run > Step*). A panel under the diagram shows
   the initial state |00⟩ (the State tab shows it too), and a green line in
   the diagram shows where you are. Stepping never takes you off the tab
   you are on. The panel has its own buttons: *Next pause* (F10), *Run to
   the end* and *Stop*.
2. Press **F10** again: the run stops at `pause "superposition"`. The
   *Amplitudes* table shows (|00⟩ + |10⟩)/√2, and in *Bloch vectors* qubit 0
   points along x with length 1: a pure state of its own.
3. Press **F10** again, past the CNOT, to `pause "entangled"`:
   (|00⟩ + |11⟩)/√2. Now both Bloch vectors have length 0, and
   *Entanglement* shows 1 bit of entropy for each qubit: neither has a state
   of its own any more.

   ![Stepping to a pause](images/studio_stepping.png)

4. Press **F5** to run the whole file. The Results tab lists `⟨Z0 Z1⟩ = 1`
   and `Z0 Z1 + X0 X1 = 2`, and *Counts* shows the 1000 samples split
   between 00 and 11, each bar with its 95% Wilson interval.

Try changing `cx q[0], q[1]` to `cz q[0], q[1]`: the diagram, the
Inspector's matrix and (after F5) the results follow.

## Tutorial 2: Grover search, and checking a result

Open **grover**. The file defines an `oracle` (marks |101⟩) and a
`diffusion` gate from smaller gates, and loops over two Grover iterations.

1. Click an `oracle` box: the Inspector shows its 8 × 8 matrix, which flips
   the sign of |101⟩ only, and confirms it is unitary to about 10⁻¹⁶.
2. Step with F10 to the first `pause "iteration"`: P(101) = 0.78125. At the
   second it is 0.9453, the textbook value sin²(5θ) with sin θ = 1/√8.
3. Run with F5, then **Ctrl+F5** (*Run > Convergence check*). For a circuit,
   the check reruns it on an independent code path (scalar kernels, no gate
   fusion) and requires every number to agree to 10⁻¹⁰; the final states
   differ by about 10⁻¹⁶.

## Tutorial 3: an annealing program, from gap to error bars

Open **maxcut**: a 6-vertex graph, annealed for T = 1, 2, 4, 8, 16.

1. The **Annealing** tab shows the problem as a table and a graph, and the
   schedule A(s), B(s). Drag a point of either curve: the anneal block in the
   file gets the new schedule as `piecewise(...)`. (Undo with Ctrl+Z.)
2. *Spectrum > Compute spectrum and gap* plots the two lowest levels of
   H(s) and marks the minimum gap Δ, here about 0.99 at s ≈ 0.58. The
   adiabatic theorem asks for T ≫ 1/Δ², so T of a few units should start to
   work. (Without fields, the problem is symmetric under flipping every spin;
   the anneal stays in the even sector, and the levels shown are that
   sector's.)

   ![Spectrum and minimum gap](images/studio_spectrum.png)

3. *Watch > Watch the anneal* runs the first sweep point (T = 1) and plots,
   as it goes, P(optimal) and the overlap |⟨g(s)|ψ⟩|² with the
   instantaneous ground state: at T = 1 the state falls behind the ground
   state around the gap; that is a diabatic transition, and why P(optimal)
   ends low.

   ![Watching the anneal](images/studio_watch.png)

4. Press **F5**. *Results > Plot* shows success_probability rising with T
   (0.08 at T = 1, 0.97 at T = 16); choose `tts99` to see the time to
   solution, which has its minimum near T = 8.
5. Press **Ctrl+F5**: the anneal is rerun with twice the Trotter steps, and
   each metric must stay within 10⁻³. If it does not, raise `steps`.

For results over many problem instances, open **spin_glass_statistics**:
`statistics over instance` turns 10 random spin glasses per anneal time
into medians with 95% bootstrap intervals, plotted with error bars.

![Medians over instances with 95% intervals](images/studio_results.png)

## Saved runs, reproducing them, and the Compare tab

Running a saved file writes a record to a `runs/` folder next to it: the
exact text that ran, the seed of every sweep point, the build and machine,
and every result (JSON and CSV). The Compare tab lists them:

- Select two records to see what differs: the program's fingerprint, the
  build, the seeds, and every metric side by side.
- *Rerun exactly* runs a record's own copy of the program again with its
  seeds, thread count and backend, then compares the two: on the same build
  every metric agrees digit for digit.

## Figures for papers

Right-click any plot (or use *Export plot…*) to save it as PDF, SVG, PNG,
pgfplots LaTeX or CSV. Every figure is written with a CSV of the exact
numbers next to it, and the provenance (program fingerprint, version,
commit) in the file. A plot never drops points silently: values it cannot
draw (not finite, or not positive on a log axis) are counted on the figure.
*File > Export > Circuit diagram* writes the diagram as PDF, SVG, PNG or a
quantikz LaTeX file.

## Trusting a result: what to check

| check | where | what it tells you |
|---|---|---|
| norm drift | Results, Diagnostics | rounding error accumulated by the run (red above 10⁻¹⁰) |
| convergence check | Ctrl+F5 | whether results depend on the Trotter step, or on the code path |
| self-test | Help > Self-test | this build gets known answers right on this machine |
| unitarity | Inspector | a custom gate or matrix is really unitary |
| seeds | every record | any run can be repeated exactly |
| How to cite | Help > How to cite | the exact build to cite |

## The command line

The same files run without the window, for scripts and clusters:

```
neqsim run program.nqs            # run, print results, save a record
neqsim check program.nqs          # errors and the cost estimate only
neqsim convergence program.nqs    # the convergence check
neqsim rerun runs/<record>           # repeat a saved run exactly
neqsim export --qasm program.nqs  # OpenQASM 3
neqsim selftest                      # known-answer checks
neqsim version                       # build, CPU target, kernels, threads
```

Options: `--seed N`, `--threads N`, `--backend simd|scalar`, `--no-record`,
`--csv`, `-o FILE`, `-q`. On macOS the tool is inside the application:
`"/Applications/neQsim Studio.app/Contents/MacOS/neqsim"`.

## Keyboard

| key | action |
|---|---|
| F5 | run every sweep point |
| F10 | step to the next pause |
| F1 | reference manual (page for the word under the cursor) |
| Ctrl+E | expand custom gates in the diagram |
| Ctrl+L | fold loops in the diagram (on by default) |
| Shift+F5 | stop |
| Ctrl+F5 | convergence check |
| Ctrl+Space | complete |
| Ctrl+wheel (diagram) | zoom |
| Delete (diagram) | remove the selected gate's statement |
