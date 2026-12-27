# Hardware pages

Each fact on these pages has a status, or the page names one for all of them:

| Status | Meaning |
|---|---|
| `sdk` | read in documents of the chip family, not checked |
| `image` | read in a stock image, not checked |
| `odi` | works in ODI OSS |
| `owrt` | in the source of openwrt-rtl960xc, which reports it from an RTL9602C board |
| `observed` | seen on stock firmware |
| `verified` | checked on a unit, with unit, image and command |

No driver writes an address or a field with the status `sdk`, `image` or `owrt` before a read on a unit confirms it. Open points are
in `QUESTIONS.md`.
