# libaaruformat (vendored)

`libaaruformat/` is a trimmed copy of [aaru-dps/libaaruformat](https://github.com/aaru-dps/libaaruformat)
(LGPL-2.1-or-later), the reader for Aaru format images (`.aaruf`, `.aaruformat`, `.aif`) that
`cdrom_aaru.c` uses. With the CMake option `AARU_STATIC` (on by default on Windows) it is linked into
the program. With the option off, `cdrom_aaru.c` loads `libaaruformat.dll` / `.dylib` / `.so` at run time,
as upstream 86Box does.

## Versions

| Part | Repository | Commit |
| --- | --- | --- |
| libaaruformat | aaru-dps/libaaruformat | `f092a0a60349821a8ca90d73c21466f70cc55ba5` (2026-12-09, 1.0.0-beta.3.2) |
| FLAC | claunia/flac | `8a66738ece86a713c8a142f7c937e0f23bab825f` |
| xxHash | Cyan4973/xxHash | `c87183a77d67f7d37e3d2d1b7eaac5e7c695e4f0` |
| BLAKE3 | BLAKE3-team/BLAKE3 | `f3149ec5bb5449af877ba20377a11008ff499fa2` |
| uthash | troydhanson/uthash | `a49bed0b4abb7dff16c73906dcdc8a9718d582d2` |
| LZMA SDK | (in the repository) | 21.03 beta |

Zstandard is not vendored: the library uses the program's system zstd (`AARU_SYSTEM_ZSTD`).

## What was kept

The library's `CMakeLists.txt`, `LICENSE`, `README.md`, `cmake-modules/`, `include/`, `src/`,
`libaaruformat.pc.in` and `3rdparty/*.cmake`. Of `3rdparty/`, only what those `.cmake` files build:
`flac/` (`cmake/`, `include/` without FLAC++ and test_libs_common, `src/libFLAC/` with
`deduplication/`, `src/share/win_utf8_io/`, `config.cmake.h.in`, licences), `lzma-21.03beta/C/`,
`xxHash/` (xxhash and xxh_x86dispatch), `BLAKE3/c/` (the C sources and the GNU/Unix assembly),
`uthash/src/`. Dropped: tests, the tool, docs, the zstd submodule, Makefiles.

## Beige changes (marked `Beige:`)

- `3rdparty/flac.cmake`: no `include(CPack)` or `include(CTest)`. CPack would replace the program's
  package configuration, and the program has its own `BUILD_TESTING`.
- `CMakeLists.txt`: install rules only without `AARU_NO_INSTALL`, and the Doxygen target only without it.

## How it is linked (`src/cdrom/CMakeLists.txt`)

The library bundles FLAC and the LZMA SDK, and Beige links other copies of both: libsndfile's FLAC and
libchdr's LZMA SDK 25.01. Linking the archives directly could leave one of those using the other's
functions. So `libaaruformat.a`, `libxxhash.a` and `libblake3.a` are first linked into one relocatable
object (`cc -r`, whole archives), and `aaru_hide_symbols.cmake` then renames every global symbol it defines,
except the library's `aaruf_*` functions, to `aaru_beige_<name>` (`.refptr.<name>` stubs to
`.refptr.aaru_beige_<name>`), with `objcopy --redefine-syms`. `aaruformat_beige.o` is what `Beige` links.

Renaming, not localizing: with `objcopy --keep-global-symbols` the bundled FLAC's `.refptr.FLAC__*` stubs
(MinGW COMDAT sections) still won the COMDAT selection over libsndfile's, and the link failed with undefined
`.refptr.FLAC__*` references from libsndfile.

To check the object: `nm -g --defined-only aaruformat_beige.o` must list nothing but `aaruf_*`,
`aaru_beige_*` and `.refptr.aaru_beige_*`. Its own compile options leave out the program's `-Wall` and
`-Werror=` flags (the code is not Beige's).

## Updating

Clone the repository with its submodules at the new commit, copy the same parts over this folder,
apply the `Beige:` changes again, check that `aaruformat_beige.o` keeps only `aaruf_*` under its own names, and check the prototypes that
`cdrom_aaru.c` declares under `USE_AARU_STATIC` against `include/aaruformat/decls.h`.
