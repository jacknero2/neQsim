# neQsim Studio reference manual

These are the pages of the reference manual that neQsim Studio shows under
*Help > Reference manual* (F1), where they can be searched. They are written
in the style of Unix manual pages, one page per topic, in three sections:

| section | contents |
|---|---|
| 1 | the application: each part of the window, and the `neqsim` command |
| 5 | the program file format: one page per statement |
| 7 | concepts: metrics, intervals, annealing, run records, ... |

Start with `neqsim-studio.1` (the window) or `nqs.5` (the file format).

## Page format

Each page is a plain-text file named `<name>.<section>`, laid out as a
manual page reads on a terminal:

```
NAME
    qubits - declare the qubit register

SYNOPSIS
    qubits n [init state]

DESCRIPTION
    Paragraphs are indented four spaces; lines of one paragraph are
    joined. `code` is set in monospace and *word* in italics.

    term
        A term (four spaces) followed by its description (eight) is
        a definition list entry.

    | A line starting with "| " is shown exactly as written.

EXAMPLES
    Every line of SYNOPSIS and EXAMPLES is shown exactly as written.

SEE ALSO
    gate(5), circuit(5)
```

A section heading is a line in capitals at the left margin. A reference such
as `gate(5)` anywhere in a page becomes a link to that page.
