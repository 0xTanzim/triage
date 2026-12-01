# Fixture provenance

Files prefixed `real_` are verbatim captures from the development host.

- Captured: 2026-11-27T23:15:58Z
- Kernel: 7.3.4-200.fc44.x86_64
- OS: Fedora Linux 44 (Workstation Edition)
- Arch: x86_64

Synthetic fixtures (`proc_stat_8cpu.txt` etc.) are hand-written to exercise
shapes that were not present on this host (8 cores, malformed input, a comm
containing parentheses, octal-escaped mount paths). Their expected values are
documented in `tests/test_parsers.cpp`.

`sys/block/nvme0n1/` is a synthetic `/sys/block` shape (one disk, two
partitions, a model string and rotational flag) used by
`test_sources.cpp`; the numbers do not describe real hardware.
