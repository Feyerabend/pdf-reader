# PDF Reader

[![Test](https://github.com/Feyerabend/pdf-reader/actions/workflows/test.yml/badge.svg?branch=main)](https://github.com/Feyerabend/pdf-reader/actions/workflows/test.yml)

A small PDF reader in C11 for macOS, Windows, Linux and web browsers. The PDF code in `core/` is written from scratch and needs only the C standard library. [SDL3](https://libsdl.org) provides the window and input.

The [releases](https://github.com/Feyerabend/pdf-reader/releases) have a zip for Windows and a single file for web browsers. For macOS and Linux, build it yourself as below. Every change is built and tested on macOS, Windows, Debian, Fedora, Arch and Ubuntu by GitHub. No paper printer or phone has been tried, so please report any errors.

## Build

### macOS

With [Homebrew](https://brew.sh):

```bash
brew install cmake sdl3
cmake -B build && cmake --build build
./build/reader file.pdf
```

### Linux

Install a C compiler, CMake, SDL3 and the Liberation fonts, which the toolbar uses:

- Debian 13 or later, Ubuntu 25.04 or later: `sudo apt install build-essential cmake libsdl3-dev fonts-liberation`
- Fedora: `sudo dnf install gcc cmake SDL3-devel liberation-fonts`
- Arch: `sudo pacman -S base-devel cmake sdl3 ttf-liberation`

```bash
cmake -B build && cmake --build build
./build/reader file.pdf
```

Printing needs CUPS (the commands `lp` and `lpstat`).

### Windows

Install [MSYS2](https://www.msys2.org), open its **UCRT64** terminal and go to this folder:

```bash
pacman -S mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,sdl3}
cmake -B build -G Ninja && cmake --build build
./build/reader.exe file.pdf
```

To start it outside that terminal, copy `SDL3.dll` from `C:\msys64\ucrt64\bin` to the folder of `reader.exe`.

A zip to pass on can be made on macOS or Linux, with mingw-w64 and the [SDL3 source](https://github.com/libsdl-org/SDL/releases). It ends up in `build-windows/`:

```bash
tools/package_windows.sh path/to/SDL3-source
```

The program is not signed, so Windows may show a warning the first time.

### Web

Install [Emscripten](https://emscripten.org). Put the [Liberation fonts](https://github.com/liberationfonts/liberation-fonts/releases) (the `.ttf` files and `LICENSE`) in a folder called `fonts/`. **Without them the toolbar has no text.**

One file that opens with a double-click, `build-one/pdf-reader.html`:

```bash
emcmake cmake -B build-one -DONE_FILE=ON && cmake --build build-one
```

For a website, as separate and smaller files:

```bash
emcmake cmake -B build-web && cmake --build build-web
python3 -m http.server 8000 --bind 127.0.0.1 --directory build-web
```

Then open http://127.0.0.1:8000/. PDFs stay in the browser; nothing is uploaded.

## Use

Ctrl on Windows and Linux, Cmd on macOS:

| | |
|---|---|
| Open | Ctrl+O, or drop a file on the window |
| Zoom | Ctrl and `+` or `-`, Ctrl and wheel, pinch, or **Fit** |
| Find | Ctrl+F, then Enter or Shift+Enter |
| Copy | drag or double-click to select, then Ctrl+C |
| Print | Ctrl+P |

`pdfpng`, built alongside the reader, turns pages into PNG files or text: `pdfpng file.pdf -r 150 -p 1-3 -o page`, or `-t` for text.

## Not supported yet

- encrypted files
- JPEG 2000, JBIG2 and CCITT fax images, common in scanned documents
- colour profiles (ICC)
- Chinese, Japanese and Korean text without embedded fonts
- links, table of contents and filling in forms

## Tests

```bash
cmake -B build-test -DSANITIZE=ON && cmake --build build-test --target shell_test
python3 tests/make_features.py features.pdf
SDL_VIDEO_DRIVER=dummy ./build-test/shell_test features.pdf out stroke
```

## Licence

MIT, see [LICENSE](LICENSE). SDL3 and the fonts have their own licences.
