# Repeat-job cleanup measurement

2026-12-11 · Step 6 · **HOST**. The multi-hour printer soak remains
**BLOCKED**. The printer stayed off.

The Debug Linux [host test](../../printsvc/tests/test_printsvc.c) has
an optional `--sample-cleanup` mode. It runs 10,000 short synthetic jobs
on a single service context. The serial endpoint is a null sink and the
test clears the flow window. Each cycle checks that the stream descriptor
is closed and that buffered commands, slot text, pending state, counters
and job metadata are clear. The usual CTest path uses 64 cycles without
sampling memory.

```sh
cmake -S printsvc -B build/ci-printsvc -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-printsvc --target deneb-printsvc-tests
build/ci-printsvc/deneb-printsvc-tests --sample-cleanup
```

One run on the build host gave the following aggregate readings from
`/proc/self/smaps_rollup`. Private memory is private clean plus private dirty.

| Completed jobs | RSS (KiB) | Private (KiB) |
| ---: | ---: | ---: |
| 100 | 2,252 | 668 |
| 1,000 | 2,256 | 672 |
| Every 1,000 from 2,000 to 10,000 | 2,256 | 672 |

After removing [generated G10](GENERATED_G10_2026-12-11.md), a second
process measured 2,328 KiB RSS and 744 KiB private at 100 jobs, then
2,332 KiB and 748 KiB at every thousand through 10,000. Absolute values
vary between processes. The comparison of interest is within each run.

The repeated cleanup path alone did not reproduce the historical staircase.
This test omits USB media, serial timing, network traffic, realistic job
sizes, elapsed-time effects, physical responses and the target allocator.
Measure the installed service through active, drained and idle windows
over a representative multi-hour run on the image before closing this gate.
