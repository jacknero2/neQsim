# The experiment file format (`.nqs`, version 1)

An experiment is one plain-text file. neQsim Studio edits it next to a live
circuit diagram, and the `neqsim` command-line tool runs the same file, so a
result can always be traced to the exact text that produced it (every run
record keeps a copy). Gate statements use OpenQASM 3 syntax; plain OpenQASM 2
and 3 programs also open directly (see [OpenQASM files](#openqasm-files)).

```
neqsim 1
qubits 3

circuit {
  h q[0]
  cx q[0], q[1]
  cx q[1], q[2]
}

measure q shots 1000
```

## Basics

- The first statement is `neqsim 1` (the format version).
- A statement ends at a newline or `;`. Newlines inside `( )` and `[ ]` are
  ignored, so long lists can wrap.
- Comments: `# …` and `// …` to the end of the line, `/* … */` anywhere.
- Errors are reported with their line and column (the editor underlines
  them; hover for the message).

## Qubits and constants

```
qubits 4                    # a register named q: q[0] … q[3]
qubits n init plus          # init zero (default) | one | plus | minus | random
qubits 3 init |0+1>         # or one character per qubit: 0, 1, + or -
const theta = pi / 8
```

Qubit `q[0]` is the most significant bit of a basis-state index: in `|011⟩`,
`q[0]` reads 0. The largest register is 28 qubits. A file with an annealing
problem and no `qubits` line gets one qubit per spin, starting in `|+⟩`.

### Expressions

Numbers (`3`, `0.5`, `1e-3`), the constants `pi` (or `π`), `tau`, `e` and
`im` (√−1, so `1im` and `2 + 0.5im` are complex), `+ - * / ^`, parentheses,
and the functions `sin cos tan asin acos atan sinh cosh tanh exp log ln sqrt
abs real imag conj min max floor ceil round pow` and
`piecewise(x, x0, y0, x1, y1, …)` (linear interpolation through the points,
constant beyond the ends). Expressions may use constants, loop variables and
sweep variables. Where an integer is needed (qubit indices, step counts,
seeds) the value must be within 10⁻⁹ of one and below 2⁵³ in size.

## The circuit

```
circuit {
  h q[0]                        # gate on one qubit
  rz(theta) q[1]                # parameters in parentheses
  cx q[0], q[1]                 # controls first, then targets
  h q                           # a one-qubit gate on every qubit of q
  for i in [0:2] { ry(i * pi / 4) q[i] }     # inclusive; [start:step:end] too
  ctrl @ s q[0], q[1]           # add a control
  ctrl(2) @ x q[0], q[1], q[2]  # add two
  inv @ t q[2]                  # the inverse
  pause "after rotations"       # stop here when stepping (F10)
  expect 0.5 Z0 Z1 - X2         # record ⟨O⟩ without collapsing the state
  measure q[0]                  # mid-circuit measurement: collapses
  barrier q                     # accepted (for OpenQASM); no effect
}
```

A file may have several `circuit` blocks and `anneal` blocks; they run in the
order written.

**Gates.** `id x y z h s sdg t tdg sx`, rotations `rx ry rz` (angle θ:
e^{−iθP/2}), `p` / `phase`, `u(θ, φ, λ)` (OpenQASM convention), `u1 u2 u3`,
two-qubit `cx` (`cnot`) `cy cz ch cp` (`cphase`, `cu1`) `crx cry crz swap
iswap rzz`, and three-qubit `ccx` (`toffoli`) and `cswap` (`fredkin`). Names
are case-insensitive.

**Your own gates** are either a sequence of gates, multiplied into one
matrix when the file is built, or a matrix you write down (checked to be
unitary):

```
gate bell a, b { h a; cx a, b }
gate zz(theta) a, b { cx a, b; rz(theta) b; cx a, b }
unitary w = [[0, 1im], [1im, 0]]

circuit {
  bell q[0], q[1]
  zz(pi / 3) q[1], q[2]
  w q[2]
}
```

**Pauli sums** (in `expect` and `observe`) are terms of a coefficient and
Pauli factors on qubit indices: `Z0 Z1`, `0.5 X0 - 1.25 Y2 Z3`, `X[i]` inside
loops.

## Results of a run

```
observe Z0 Z1 + 0.5 X0           # expectation values of the final state
measure q shots 1000             # sample the final state (it is not collapsed)
measure q[0], q[2] shots 500     # or some of its qubits
report success_probability, tts99
```

`measure … shots N` draws `N` samples from the final state; the Results tab
shows the counts with 95% Wilson intervals. Only one final measurement is
allowed.

## Annealing

A `problem` defines the Ising Hamiltonian
H_P = Σ J_ij Z_i Z_j + Σ h_i Z_i + c (with Z|0⟩ = +|0⟩), and an `anneal`
evolves under H(s) = A(s) H_D + B(s) H_P, H_D = −Σ X_i, from the ground state
of H_D (|+⟩ on every spin), as a Trotterized circuit.

```
problem ising {
  field 0, 0.5                  # h_0
  coupling 0, 1, -1             # J_01
  offset 2
  for i in [1:3] { coupling i, i + 1, -1 }
}
problem maxcut { edge 0, 1; edge 1, 2, 2.5; edges "graph.txt" }  # lines "i j [w]"
problem qubo { entry 0, 0, -1; entry 0, 1, 2; matrix "q.csv" }    # minimize xᵀQx
problem partition { numbers 4, 5, 6, 7, 8 }
problem spinglass { spins 10; seed instance; fields 0.1 }        # Sherrington–Kirkpatrick

anneal {
  time = 10                     # T (default 10)
  steps = 200                   # Trotter steps (default max(20, ⌈10 T⌉))
  trotter = 2                   # splitting order, 1 or 2 (default 2)
  A(s) = 1 - s                  # driver schedule, s = t / T (default 1 − s)
  B(s) = s                      # problem schedule (default s)
  pause_every = 20              # pause every 20 steps, to watch it
}
```

`steps_per_unit_time = k` is an alternative to `steps` (steps = ⌈kT⌉). File
names are relative to the experiment's folder. Energies are reported with the
offset included; for MaxCut the energy is minus the cut weight.

The status bar warns when a Trotter step is coarse (a rotation angle above
0.5 rad); the convergence check (Ctrl+F5) reruns with twice the steps and
reports whether the results moved.

## Sweeps and statistics

```
sweep T in [1, 2, 5, 10]        # a list
sweep instance in [1:20]        # an inclusive range ([start:step:end] too)
statistics over instance
```

Every combination of sweep values is run (the first sweep varies slowest);
the variables can be used anywhere an expression is allowed. With
`statistics over v`, each metric is summarized over `v` for every value of the
other sweeps, as a median with a 95% bootstrap interval; the Results tab plots
these with error bars.

## Metrics

| name | meaning |
|---|---|
| `success_probability` | probability of measuring an optimal (ground-state) assignment |
| `expected_energy` | ⟨H_P⟩ of the final state |
| `ground_energy` | lowest energy of the problem (brute force) |
| `approximation_ratio` | (E_max − ⟨E⟩) / (E_max − E_min): 1 at the optimum |
| `tts99` | time to solution with 99% confidence: T ln(0.01) / ln(1 − p) |
| `most_likely_energy`, `most_likely_probability` | the most likely assignment's energy and probability |
| `norm_drift` | \| ‖ψ‖ − 1 \| at the end of the run (rounding error) |
| `seconds` | wall-clock time of the simulation |

`expect` and `observe` results are reported under their own text.

## Run settings

```
run {
  seed = 42                     # fixes every random choice (below 2^53)
  threads = 4                   # or auto (default: all cores)
  backend = scalar              # auto (default) | simd | scalar
  fusion = 5                    # largest fused block in qubits; 0 turns fusion off
}
```

Without a seed, each run picks one at random and records it, so any run can
be repeated exactly (Compare tab: *Rerun exactly*; command line:
`neqsim rerun`).

## OpenQASM files

A file starting with `OPENQASM 2.0;` or `OPENQASM 3;` is read as OpenQASM:
`qreg`/`qubit[n]` registers keep their names, `include "qelib1.inc"` /
`"stdgates.inc"` are accepted, the gates above (and `gate` definitions) work
as written, and measurements at the end become a 1024-shot sample of the
final state. *File > Export > OpenQASM 3* writes any circuit (without matrix
gates or random initial states) back out.

## Run records

When a saved file is run, a folder `runs/<date>_<time>_<name>/` next to it
receives `experiment.nqs` (the exact text), `record.json` (seeds, build,
machine, every metric and diagnostic), and `results.csv`,
`statistics.csv`, `counts.csv` and `probabilities.csv`.
