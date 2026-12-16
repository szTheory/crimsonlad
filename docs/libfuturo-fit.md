# libfuturo native fit

A source-linked C consumer and a second consumer linked through a relocated
libfuturo 0.2.0 installation compiled and ran. Both returned the same profile
results.

| Profile query | Result | Observed contract |
| --- | --- | --- |
| `synthetic-v1` | `LF_OK` | Synthetic steps, Gray8 2 × 2 video, input mask `0x00000003`. |
| `nesturbator-ntsc-v1` | `LF_OK` | Frame work units, RGB24 256 × 240 video, two-port input mask `0x0000ffff`, mono S16 audio at 48000 Hz. |
| `virtualboy-ntsc-v1` | `LF_INVALID_ARGUMENT` | This identifier is absent from the tested package. |

The NES profile reports frame cadence `0/0`, which leaves the steady frame
rate undeclared. The video request carries one destination and stride. Each
result has one format, geometry and extent. A native Virtual Boy route would
need a registered profile, independent pad bindings, declared cadence and
a contract for labeled eye output. The tested release route uses libretro.
