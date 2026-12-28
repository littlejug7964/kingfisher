# Third-party code

| File | From | Version | Licence |
|---|---|---|---|
| `stb_image.h` | https://github.com/nothings/stb, commit `21866938dc8288aec83f31bb02e655a0d3847cd7` | 2.34 | MIT or public domain, text at its end |

SHA-256 of `stb_image.h`: `dfc2aadda6295f67f677587773f25e5bf8c8ad427ed0db7c518525c91e72e020`

The files are unchanged. `source/ctr/decode.c` uses functions inside `stb_image.h` that are not part of its
public interface, so check that file and run the tests when upgrading.
