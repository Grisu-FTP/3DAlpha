# Toolchain setup

## devkitPro — installed

Verified on this machine (devkitPro repos added to the system pacman, `3ds-dev` installed):

| Tool | Version |
|---|---|
| `arm-none-eabi-gcc` | devkitARM 16.1.0 |
| `picasso` | 2.7.2 |
| libctru / citro3d / citro2d | present in `/opt/devkitpro/libctru` |
| `smdhtool`, `3dsxtool`, `3dslink`, `tex3ds`, `bin2s`, `mkromfs3ds` | `/opt/devkitpro/tools/bin` |

On Arch-family systems the packages come from the devkitPro repo per the
[official instructions](https://devkitpro.org/wiki/devkitPro_pacman).

Then, in your shell profile:

```sh
set -gx DEVKITPRO /opt/devkitpro
set -gx DEVKITARM /opt/devkitpro/devkitARM
set -gx PATH $DEVKITPRO/tools/bin $DEVKITARM/bin $PATH
```

(This machine uses fish; adapt for other shells.)

Verify:

```sh
arm-none-eabi-gcc --version
picasso --version
ls $DEVKITPRO/libctru/lib/libcitro3d.a
```

## makerom and bannertool — NOT in devkitPro

`.3dsx` builds work with what's installed. **CIA packaging does not**: devkitPro does not distribute
`makerom` or `bannertool`. Both come from
[3DSGuy/Project_CTR](https://github.com/3DSGuy/Project_CTR) (or a maintained community fork) and go
somewhere on `PATH`. CI builds `makerom` from source at a pinned tag rather than downloading the
release binary, which is linked against a newer glibc than the devkitPro image has — see
[build-versions.md §CI](build-versions.md#ci).

**`bannertool` is needed after all.** The icon and the banner are two different files: the icon
comes from `ctr_generate_smdh` and the CIA takes it with `-icon`, but that is only the HOME Menu
grid. The **top screen** is the banner, a CBMD built by `bannertool` from a 256x128 image and an
audio clip, and passed with `-banner`. A CIA built without one installs and runs with a blank top
screen, which is what every build before this had.

**The original `Steveice10/bannertool` is gone** — the repository 404s, which is worth knowing
before following an old README into it. The maintained fork is
[Epicpkmn11/bannertool](https://github.com/Epicpkmn11/bannertool), and its release carries the same
v1.2.0 binary:

```sh
curl -fsSL -o /tmp/bannertool.zip \
  https://github.com/Epicpkmn11/bannertool/releases/download/v1.2.2/bannertool.zip
unzip -qo /tmp/bannertool.zip -d /tmp/bannertool
install -m755 /tmp/bannertool/linux-x86_64/bannertool "$DEVKITPRO/tools/bin/bannertool"
```

**Unlike makerom, this one is downloaded rather than built**, and that is a measurement and not a
preference: the prebuilt binary needs at most `GLIBC_2.14` where makerom's release needed 2.38, so
it runs on the CI image's 2.36 and makerom's did not. The devkitPro installer's own prefix
(`~/devkitpro/tools/bin`) is a common place for it, and CMake looks there and in `$DEVKITPRO/tools/bin`
as well as on `PATH`.

The same four commands work locally, and take about two seconds:

```sh
git clone --depth 1 --branch makerom-v0.19.0 https://github.com/3DSGuy/Project_CTR.git /tmp/project_ctr
make -C /tmp/project_ctr/makerom deps -j"$(nproc)"
make -C /tmp/project_ctr/makerom -j"$(nproc)"
install -m755 /tmp/project_ctr/makerom/bin/makerom ~/.local/bin/makerom
```

**`find_program` result is cached, so installing it is not enough on an already-configured tree.**
`MAKEROM_EXE:FILEPATH=MAKEROM_EXE-NOTFOUND` sits in `build/<ver>/CMakeCache.txt` and CMake will not
look again; the `cia` target simply does not exist, with no message saying why. Re-run the configure
step (`arm-none-eabi-cmake -S . -B build/<ver> -DMCVER=<ver>`) after installing. Editing the cache
entry out by hand corrupts it — the `//Path to a program.` line above it has to go too. The same is
true of `BANNERTOOL_EXE`, where the symptom is quieter: the build says so at configure time and
then produces a bannerless CIA.

## Pillow, for the icon and the banner

The HOME Menu art is drawn at build time by `tools/make_packaging_art.py`, which needs Pillow:

```sh
sudo pacman -S python-pillow     # or: apt install python3-pil, pip install Pillow
```

Its absence is not an error — the build says `Pillow not found` and falls back to devkitPro's
default icon — so a fresh clone still produces a runnable 3DSX. The configure step prints which of
the three it found, and that line is worth reading before wondering why an icon did not change:

```
-- Pillow found - drawing the icon and banner (badge a1.1.2)
-- bannertool found - the CIA gets a HOME Menu banner
-- makerom found - 'cia' target available (UniqueId 0xFF3A0)
```

This matters as soon as multiple versions are in play: `.3dsx` files coexist by filename, but
installing several versions onto the HOME menu at once requires CIAs with distinct title IDs — see
[build-versions.md](build-versions.md). The build must therefore treat CIA output as optional and
skip it with a clear message rather than failing, so a fresh clone still builds something runnable.

## Portlibs we rely on

```sh
sudo dkp-pacman -S 3ds-zlib 3ds-libpng
```

`miniz` and `lodepng` are vendored in-tree instead (single-file, no build-system friction, and we
need miniz's zip reader for texture packs anyway). **libdeflate** is vendored too, for the inflate
benchmark described in [3ds-performance.md §8](3ds-performance.md).

## Host build

The core also builds for Linux, which is where most development and all unit testing happens. It
needs a C++17 compiler, CMake, SDL2 and an OpenGL 3.3 loader:

```sh
sudo pacman -S cmake sdl2 mesa
```

## Building

The core is the `AlphaCore/` submodule: run `git submodule update --init` once after cloning.
The 3DS build is **per game version** — see [build-versions.md](build-versions.md).

```sh
# 3DS: produces build/a1.1.2/3DAlpha-a1.1.2.{3dsx,cia}
make VERSION=a1.1.2
make all-versions

# Host: unit tests and the SDL2 desktop build
cmake -B build-host -DCMAKE_BUILD_TYPE=RelWithDebInfo -DSANITIZE=ON
cmake --build build-host
ctest --test-dir build-host
```

The 3DS target uses a Makefile based on devkitPro's `3ds_rules` (citro3d's and craftus's Makefiles
are good templates). The host target uses CMake. They share the same source lists via a generated
file so neither can silently drift.

## Packaging: the RSF file

An RSF template drives `makerom`; `tools/configure.py` substitutes the per-version `Title`,
`ProductCode` and `UniqueId` into it.

Two exheader sections are **mandatory** and were missing until the CI build first exercised this
path: `SystemCallAccess` and `ServiceAccessControl`. Without them `makerom` does not warn, it fails
(`[EXHEADER ERROR] Parameter Not Found`). Both are the standard homebrew lists, with one entry that
is specific to us: **`ptm:sysm`**, because `osSetSpeedupEnable()` goes through PTMSYSM — leave it
out and the New 3DS clock is lost silently. There is also no `RomFs` section: nothing ships inside
the title (see [assets.md](assets.md)), and `makerom` fails outright on a `RootPath` that does not
exist.

**Those two fail loudly. The memory mappings do not, and that is the worse failure.** A missing
`IORegisterMapping`/`MemoryMapping` range is not a `makerom` error, not a warning, and not visible
in the `.cia` — it is a region the kernel declines to map, and the first anyone hears of it is a
data abort on hardware. We shipped exactly that: no DSP mapping, so `ndspInit` faulted on launch
while the identical `.3dsx` ran fine under the Homebrew Launcher, which lends us its host title's
permissions. See [crashlogs/010-cia-dsp-memory-unmapped](../crashlogs/010-cia-dsp-memory-unmapped/).

To check what a built CIA actually grants, scan it for ARM11 kernel capability descriptors with the
`0b11111111100x` prefix — `0xFF81FF00`/`0xFF81FF80` is the DSP range, present twice (exheader and
access descriptor). Two CIAs built from one ELF and two RSFs differ in nothing else, which is how
the fix was confirmed without a console.

The shared settings that matter for performance:

```
SystemModeExt  : 124MB    # New 3DS extended memory
CpuSpeed       : 804MHz   # New 3DS clock
EnableL2Cache  : true     # New 3DS L2
CanAccessCore2 : true     # exclusive extra core for the chunk worker
MemoryType     : Application
StackSize      : 0x40000

FileSystemAccess:
  - DirectSdmcWrite       # required to read/write sdmc:/alpha from a CIA
```

Recent Luma3DS no longer forces the New 3DS clock from RSF alone, so also call
`osSetSpeedupEnable(true)` at runtime. Both, not either.

Old 3DS application memory stays at the 64 MB default unless measurements force otherwise; raising
it via the exheader reduces compatibility and should be a deliberate, measured decision.

## Running

| Target | How |
|---|---|
| Emulator | **Azahar** — the maintained fork of Citra, which is discontinued. Fast iteration, GPU debugging, but its timing is not the hardware's. |
| Hardware (3dsx) | Copy `3DAlpha.3dsx` to `sd:/3ds/` and launch from the Homebrew Launcher. |
| Hardware (cia) | Install `3DAlpha.cia` with FBI. **Required** for the New 3DS clock/memory settings — the Homebrew Launcher path does not apply the exheader. |
| Net loading | `3dslink` over Wi-Fi to hbmenu, the fastest hardware iteration loop. |

Performance numbers only count from **hardware**, and from **both** models — the memory and clock
envelopes differ enough that testing one will mislead you about the other.

## Debugging

- `Crash`-style handler that dumps registers and a stack trace to `sdmc:/alpha/crash.txt`
  (craftus's `misc/Crash.c` is a good model).
- Logging to SD behind a compile-time switch; SD writes are slow enough to change what you are
  measuring.
- The in-game debug overlay ([3ds-performance.md](3ds-performance.md)) is the primary profiling tool
  on hardware.
- For logic bugs, reproduce on the host build under ASan/UBSan first. That is the entire reason the
  host target exists.
