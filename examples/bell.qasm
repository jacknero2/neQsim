// A plain OpenQASM 2 file opens directly: the gates become the circuit
// and the final measurements a 1024-shot sample.
OPENQASM 2.0;
include "qelib1.inc";
qreg q[2];
creg c[2];
h q[0];
cx q[0], q[1];
measure q -> c;
