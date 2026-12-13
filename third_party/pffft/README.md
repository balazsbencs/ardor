# PFFFT dependency notice

Single-precision PFFFT (Pretty Fast FFT) is vendored from:
https://github.com/marton78/pffft
Commit: `924273544d4c67af12bc15307d69d762273bb4b3`

License: BSD-like FFTPACKv5 / UCAR permissive license (see `LICENSE`).
Only the single-precision float implementation (`pffft.c`, `pffft_common.c`,
SIMD float headers, and CPU cache tuning tables) is included.
