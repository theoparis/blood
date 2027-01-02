# Secondary C benchmark suite (10 kernels)

Clean-room C11 kernels kept separate from the 18-kernel primary dev suite in
`bench/backend/c/`, used as a secondary dev suite after prior inspection and tuning (see
[backend/docs/CONTRACT.md](../../../backend/docs/CONTRACT.md)). Each kernel is self-contained, uses only
standard C headers (`sqrt` in `fft.c`/`raytrace.c`, no trig/exp/log libm calls),
avoids undefined behavior, takes an optional `small` argument for fast runs, and
prints one deterministic checksum line.

Kernels: `fft`, `aes128`, `blake2s`, `dijkstra`, `radix_sort`, `json_scan`,
`lz_match`, `regex_vm`, `raytrace`, `bwt_mtf`.

Run with the benchmark driver pointed at this directory:

```sh
build/bbtool bench --bench-dir bench/backend/c_extra --only fft --only aes128 --scale med
```

When `--bench-dir` points to a directory other than the default
`bench/backend/c`, `bbtool bench` discovers the `.c` files in that directory
directly (and `--only` narrows the selection). Small runs can also be
checked directly by compiling any file with
`clang -std=c11 -O2 -ffp-contract=off <kernel>.c -lm` and running it with
`small`.
