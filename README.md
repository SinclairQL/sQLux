# sQLux (or QL Sux according to DaveP)

sQLux is a [Sinclair QL](https://en.wikipedia.org/wiki/Sinclair_QL) emulator. It runs on Linux (including Rapsberry Pi), Mac and MS Windows. It is based on uQlx but with SDL3 used as its OS layer.

sQLux adds several features over the uQlx base code. See the [Documentation](docs/sqlux.md) for more details.

sQLux is in active development, with new functionality added regularly. However, the latest releases and packages are suitable for normal use.


## MCP server

On Linux and macOS, an MCP client can launch sQLux through the Python 3 stdio
server. Build sQLux and configure a ROM as usual, then add a server entry like
this to your client:

```json
{
  "mcpServers": {
    "sqlux": {
      "command": "python3",
      "args": [
        "/path/to/sQLux/tools/sqlux-mcp.py",
        "--cwd", "/path/to/ql-data",
        "/path/to/sQLux/build/sqlux",
        "-f", "sqlux.ini"
      ]
    }
  }
}
```

Use the directory containing your emulator configuration, ROMs and devices
as `--cwd`. CMake installs the launcher as `sqlux-mcp`. The launcher starts a
new emulator for the session and closes it when the client disconnects. It
uses a private local connection to the emulator and requires only Python's
standard library. For headless Linux, set `SDL_VIDEODRIVER=dummy`; sQLux then
falls back to the software renderer and loads no shaders.

| Tool | Input and result |
| --- | --- |
| `press_key` | Press and release an SDL key name, such as `F1`, `Return` or `A`. Use `modifiers` for any combination of `shift`, `ctrl` and `alt`. The default hold is 100 ms. |
| `read_memory` | Read 1–65,536 bytes at a decimal or hex QL address, such as `"0x20000"`. Returns base64-encoded raw backing bytes. Reads bypass memory-mapped I/O handlers. |
| `read_screen_memory` | Return the active screen buffer as base64 with its address, byte length, dimensions, stride, display mode and blanking state. |
| `capture_screen` | Return the latest completed guest video frame as a native-resolution PNG. Screen data is available after the guest starts drawing frames. |

<a id="releases-anchor"></a>
# Releases

Automatic builds are run and releases are available for the following architectures/O.S.:

- Linux Ubuntu 22.04

  - `aarch64` [arm v8](https://en.wikipedia.org/wiki/AArch64)

  - `armv7  ` (armhf kernel)

- Linux Debian

  - Debian 11 Bullseye

    - `armv7  ` (armhf kernel)

  - Debian 10 Buster

    - `armv7  ` (armhf kernel)

        tested on RaspberryPI 400

- MacOS Intel

- Windows (built w/ MSYS2)
  - 64bit

Releases are uploaded on Github automatically whenever a new tag, merge or pull request is pushed:

- `tags` on `master` branch: Stable releases
  - The tag string is used as part of the releases description and artifacts names

- `master` branch: Development Releases
  - Every commit or pull into master branch generates a pre-release artifact
  - older Development Releases are overwritten each time a new non-tagged build is run

# Building

Some Basic TL;DR instructions will follow for some architecture/O.S.

For more build tips, see Github Actions commands in `.github/workflows/*.yml` definitions.

## Dependencies
### Debian/Ubuntu

```
apt install build-essential cmake git libsdl3-dev
```
### Fedora

```
dnf install cmake gcc gcc-c++ git SDL3-devel
```

## All Platforms

SDL 3.4 or later is needed for the CRT shader; with older SDL3 versions
`SHADER` is ignored. The args, inih and sds libraries are downloaded by cmake
when the build is configured.

```
git clone https://github.com/SinclairQL/sQLux/
```

## Building Linux

sQLux has switched to using cmake as its build system

1. Install dependencies as per above chapter

1. Build and test
    ```sh
    make
    # then test the binary
    ./build/sqlux --help
    ```

## Building MacOS

1. Install dependencies

   Dependencies are available with [Homebrew](https://brew.sh/)

    ```sh
    brew install cmake sdl3
    ```

2. Build and test

    ```sh
    make
    # then test the binary
    ./build/sqlux --help
    ```

## Building a universal macOS app

This builds `sQLux.app`, a single bundle that runs natively on both Apple
Silicon and Intel Macs (macOS 11 or later). cmake downloads SDL3 and builds
it as a universal static library, so the app has no Homebrew runtime
dependencies.

1. Install the build tools

    ```sh
    brew install cmake ninja
    ```

2. Build

    ```sh
    make macos
    # check that both architectures are present
    lipo -info build-macos/sQLux.app/Contents/MacOS/sQLux
    ```

3. Run it from the Finder, or with `open build-macos/sQLux.app`

When started from the app bundle without a `sqlux.ini` in the working
directory, sQLux uses `~/Library/Application Support/sQLux`. On first launch
that directory is populated with the default `sqlux.ini`, ROMs and microdrive
directories shipped in the bundle; files already there are never overwritten. Edit `sqlux.ini` there to change the configuration. Passing
`-f`/`--config` keeps the usual behaviour.

The bundle is ad-hoc signed. To sign for distribution, add
`-DSQLUX_CODESIGN_IDENTITY="Developer ID Application: ..."` to the cmake
configure step, then notarize the app. The CRT shader (`SHADER` in
`sqlux.ini`) is built in and uses Metal.

## Building MinGW on Linux

Instructions based on debian/ubuntu distro, for other distros you will have to modify as appropriate

Download the SDL3 mingw SDK and adapt the following to your environment/version.
The SDL3 development libraries can be found [here](https://github.com/libsdl-org/SDL/releases):

```sh
    tar xvf SDL3-devel-3.4.20-mingw.tar.gz
    cd SDL3-3.4.20/
    sudo make install-x86_64 DESTDIR=/usr/x86_64-w64-mingw32
```

Now the mingw version of SDL3 is available and we can build sQLux for Win64

    make mingw64

## Building MinGW on Windows

Install MSYS2 from here https://www.msys2.org/

Run the mingw64 environment

Install the toolchain and SDL3

```sh
    pacman -Sy mingw-w64-x86_64-toolchain
    pacman -Sy mingw-w64-x86_64-cmake
    pacman -Sy mingw-w64-x86_64-sdl3
```

Create the build directory and compile

```sh
    make
    # then test the binary
    ./build/sqlux --help
```

This will generate `sqlux.exe`. Dependencies are statically linked, so `sqlux.exe` will run without the need for additional dlls.

## MinGW pthreads/win32 threads

The 64bit build using mingw requires the winpthread library for the high definition timer
support.

The 32bit build can be built using win32 threads for XP compatibility and therefore does
not include the high resolution timer support.

# uqlxrc

The emulator currently reads an existing uqlxrc file, so it will re-use any uQlx setup already existing.

NOTE: ROMIM has changed to now only accept 1 rom name

NOTE: RAMTOP is where in memory the top of the ram is, not the amount of ram.
As ram on QL starts at 128k in memory map then to created a 128k QL you
need to set RAMTOP = 256

sQLux supports additional parameters over those used for uqlxrc. See the [Documentation](docs/sqlux.md) for more details.

# Shader support
sQLux has support for GPU shaders, to emulate the effects seen when using a CRT display. See the [Shader documentation](docs/shaders.md) for more details.

## Developers notes

### Automatic build and upload to Github Releases

1. update `CHANGELOG.md` using [Keep a Changelog](https://keepachangelog.com/en/1.0.0/) best practices

    Use `[Unreleased]`  during normal development phases
    - this will trigger a `latest` release build and upload

    When ready, modify the version to something meaninful.

    Any version different from `[vx.x.x]` or `[vx.x.x-some-text]` will result in:
    - possibly missing Release Body text
    - a `latest` release build and upload.

2. commit

    ```sh
    $ git commit -m "Releasing v1.0.7-rc1"
    [dev-newci-4 51379d4] Releasing v1.0.7-rc1
    2 files changed, 11 insertions(+), 4 deletions(-)
    ```

3. create tag

    Optional.

    If no tag is pushed, the workflow will overwrite/create a `latest` release.
    ```sh
    $ git tag v1.0.7-rc1
    ```


4. push commits && tags at the same time

    ```sh
    $ git push origin dev-branch --tags
    Enumerating objects: 11, done.
    Counting objects: 100% (11/11), done.
    Delta compression using up to 8 threads
    Compressing objects: 100% (5/5), done.
    Writing objects: 100% (6/6), 657 bytes | 657.00 KiB/s, done.
    Total 6 (delta 3), reused 0 (delta 0), pack-reused 0
    remote: Resolving deltas: 100% (3/3), completed with 3 local objects.
    To https://github.com/<repo>
      b66ef20..51379d4  dev-branch -> dev-branch
    * [new tag]         v1.0.7-rc1 -> v1.0.7-rc1
    ```
