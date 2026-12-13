# Vendored Decoder Modules (`utf8`, `scan`, `grapheme`)

This directory contains a selective standalone export from the **Decoder**
Unicode library (MIT License, see `LICENSE` and `NOTICE`), embedded as an
internal implementation dependency of `libmsf.a`.

- **Source commit:** `7586db632245ddaafc0f4e0d154d55a43308f7c3` (see `PROVENANCE.txt`)
- **Unicode version:** `18.0.0`
- **Exported modules:** `utf8`, `scan`, `grapheme`
- **Symbol isolation:** Compiled with `-fvisibility=hidden` and localized inside
  `libmsf.a`; no `decoder_*` symbols are exported from `libmsf.a`. Consumers
  linking both `libmsf.a` and their own `libunicode.a` do not collide.

## How to Refresh

Do not hand-edit files in `utf8/`, `scan/`, or `grapheme/`. Re-export from the
Decoder repository using its built-in standalone exporter:

```sh
make -C /path/to/decoder export MODULES="utf8 scan grapheme" DEST=/path/to/msf/third_party/decoder
cp /path/to/decoder/LICENSE /path/to/decoder/NOTICE /path/to/msf/third_party/decoder/
```

*(Note: Decoder's `make export` writes `PROVENANCE.txt` but does not currently
copy `LICENSE` and `NOTICE`; copy them alongside the export until upstream
export includes them automatically.)*
