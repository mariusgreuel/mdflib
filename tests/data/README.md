# Test data

| File | MDF version | Writer (`id_prog`) | Content |
|---|---|---|---|
| `compare_mdf_310_expected.dat` | 3.10 | | Mixed integer/float types, arrays, linear conversions |
| `compare_mdf_330_expected.dat` | 3.30 | | Same as above |
| `compare_mdf_400_expected.mf4` | 4.00 | `BCU` | Same signals: 32 records, 23 channels, 10 ms raster |
| `compare_sincos_330_expected.dat` | 3.30 | | Sine/cosine, see below |
| `compare_sincos_410_expected.mf4` | 4.10 | `rbmdflib` | DG 0: 1000 records at 1 ms; DG 1: 100 records at 10 ms |

The files were written by external tools and are used as interoperability references.

The sincos files store `t`, `sin(2πt)` and `cos(2πt)` for `t` in [0, 1):
- 1 ms group: INT8 values with factors 1/16 (sin) and 1/128 (cos).
- 10 ms group: INT16 with factor 1/1024 (sin) and INT32 with factor 1/65536 (cos).

Physical values match the functions within one quantization step. One exception: in the 1 ms
group, cos values ≥ 127.5/128 overflow INT8 and are stored as -128, i.e. -1.0.
