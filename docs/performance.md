# CPU benchmark procedure

Run `make clients` for the baseline and candidate in separate directories with the same compiler,
optimization level and architecture. From the candidate checkout run

```sh
python3 tools/compare_cpu.py ../baseline/build/clients build/clients
```

The script starts Xvfb, generates a UI font and runs the CPU benchmarks on the
same core where Linux affinity is available. It alternates which build runs
first, discards two warmup pairs and compares medians over 24 pairs. A cost
increase above 5% on any measurement gives a nonzero exit status. Avoid
running other test jobs or builds at the same time.

* `perf_anim` reports frames per second for 4,000 frames. The script converts
  the rate to microseconds per frame.
* `perf_flood` runs each kernel for a fixed time. The script compares
  milliseconds per megapixel for fill and lines and milliseconds per thousand
  strings for text. These are reciprocal throughputs. The benchmark does
  not report a composite frame rate.

## Design token and settings changes

Local observation on Ubuntu 24.04 with GCC 13, Xvfb and AVX2. The baseline
was `98afebf`. An initial controlled run measured a 6.36% increase in line
cost. The renderer object was byte-identical between those builds. The cause
of that variation is undetermined. The candidate including `a742713` routes
horizontal lines through the existing span kernel. The canvas test checks
the resulting pixels and clipped damage.

| Median cost | Baseline | Candidate | Change |
| --- | ---: | ---: | ---: |
| Animation, µs/frame | 90.0001 | 90.2503 | +0.28% |
| Fill, ms/Mpix | 0.1017 | 0.1017 | 0.00% |
| Text, ms/kstrings | 0.0460 | 0.0460 | 0.00% |
| Horizontal lines, ms/Mpix | 3.6443 | 0.1162 | −96.81% |

These measurements cover the example workloads. They do not measure display
latency, compositor presentation pacing, physical GPU work or desktop power
consumption.

## Rounded coverage and image sampling

With candidate `5d81ed3` and the same baseline, the paired Xvfb experiment
gave the following costs. The moving discs in `perf_anim` can reuse cached
masks when their pixel coordinates change by whole numbers.

| Median cost | Baseline | Candidate | Change |
| --- | ---: | ---: | ---: |
| Animation, µs/frame | 90.2503 | 51.4999 | −42.94% |
| Fill, ms/Mpix | 0.1085 | 0.1085 | 0.00% |
| Text, ms/kstrings | 0.0460 | 0.0460 | 0.00% |
| Horizontal lines, ms/Mpix | 3.6644 | 0.1173 | −96.80% |
