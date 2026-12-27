# Security

## Report a problem in private

Open the **Security** tab of this repository and choose **Report a vulnerability**. Only the maintainers see the
report. Don't open a public issue for a security problem.

Say what you ran, what happened, and which version or commit you used. The maintainer,
[@vromanov](https://github.com/vromanov), answers in the report.

Only the newest release, and `main`, get fixes. A problem that the upstream port has too is passed on to it in
private.

## What this covers

The most serious kind of report is a proof that the checker accepts and that is wrong.

No proof covers:

- the changes of this fork to the compiler and to AnTT,
- the DLL's reader of packs, and the C layer that answers Linux's system calls on Windows,
- the programs that the compiler makes for Windows: they come from proved source through a compiler step that no
  theorem covers,
- Windows and the hardware.

The compiler and the programs it makes are code that nobody has reviewed as a whole. Run them in a sandbox.
