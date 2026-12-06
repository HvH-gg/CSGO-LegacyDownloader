# legacyfix — CS:GO legacy server security plugin

A [Metamod:Source](https://www.sourcemm.net/) plugin that applies a runtime
security fix to an already-running **CS:GO legacy dedicated server** (Source 1).
Retired CS:GO builds predate Valve's fixes for several Source-engine
vulnerabilities; this plugin closes a **client → server** hole in the server
process at runtime, so you can protect a live server in place without
re-downloading or swapping its binaries.

It is a drop-in companion to the
[CSGO Legacy Downloader](../../README.md) and its
[client-side patcher](../README.md), but installs and runs entirely on its own —
you do not need the downloader or the client patcher to use it.

Original game files are never modified on disk — the fix is applied in memory
when the server loads. On Windows, restart the server to unload a plugin whose
parser guard was installed; Metamod cannot unload that code while the engine
vtable points into it.

## What it fixes

| ID | Vulnerability | Direction | Status |
|---|---|---|---|
| `listenevents-mask-count` | `CCLCMsg_ListenEvents` event-mask word count is parsed without being clamped to `MAX_EVENT_NUMBER / 32` = 16, but the server copies it into a fixed 16-word bit vector → out-of-bounds write in the server process from a crafted client message. | client → server | **Implemented, structurally validated against the Linux dedicated-server engine (`bin/engine.so`) of the 2016 / 2018 / 2019 / 2020 builds and the final 2023 build, and the 2018 Windows `engine.dll`.** |

The plugin **self-validates** against the live engine binary before it changes
anything: on any build it does not recognise (wrong version, already patched,
unexpected bytes) it changes nothing, logs `NotApplicable`, and lets the server
start normally. It never blocks server startup.

### How the fix works

The receiving (server) side parses the event mask and later copies that many
words into a 16-word vector without a bound. On **Windows**, where the compiler
folds all the message parsers into one shared function, the plugin redirects this
message's own parser vtable slot to a guard that runs the real parser and caps
the decoded word count at 16. On **Linux**, where each message has its own
parser, it instead tightens the parser's existing length check — a `cmp eax, <cap>`
against a generic serialized-size cap — down to this message's real maximum (66
bytes = tag + len + 16×4), so an over-long event mask takes the parser's own
reject path and the engine drops the message. That cap value differs from build
to build (`0x3FFFC`, `0x7FFFC`, `0xFFFFC` were all observed), so the plugin
matches the cap *family* (`0x000?FFFC`) rather than one fixed number and requires
a single unambiguous match before it rewrites anything. Both leave the normal packed
message untouched; neither adds code on a hot path. The Linux limit can reject
valid unpacked or mixed encodings with at most 16 words.

## Compatibility

- **CS:GO legacy dedicated servers (Source 1), x86** — the 2016 / 2018 / 2019 /
  2020 builds served by the downloader, plus the final 2023 build, Windows and
  Linux. On Linux the fix is verified against the actual dedicated-server engine
  (`bin/engine.so`) of all five builds; any build it does not recognise
  self-validates and is left untouched.
- **Not CS2.** CS2 is a different engine (Source 2) and needs Metamod:Source 2.x;
  this plugin will not load there, and the message/parser it targets does not
  exist in that form.
- Requires **Metamod:Source 1.10+** installed on the server.

## Install (from a release)

Each tagged release of this repository attaches the built plugin.

**Easiest — the bundle.** Download the archive for your server's platform
(`legacyfix-plugin-linux.zip` or `legacyfix-plugin-windows.zip`) and extract it
into the server's `csgo/` folder (the one that already contains
`addons/metamod/`). It already has the right layout:

```
csgo/addons/legacyfix/bin/legacyfix_mm.so    # or .dll on Windows
csgo/addons/metamod/legacyfix.vdf
```

**By hand.** Or grab the loose files — `legacyfix_mm.so` (Linux) or
`legacyfix_mm.dll` (Windows), plus `legacyfix.vdf` — and place them at the two
paths above yourself.

Either way, that is all — Metamod loads the `.vdf` on the next map change or
server restart.
Confirm it is live in the server console:

```
meta list
```

`legacyfix` should appear as a running plugin, and the server log carries a
`[LEGACYFIX]` line reporting the applied patch (or `NotApplicable` on an
unrecognised build).

To remove it, delete `addons/metamod/legacyfix.vdf` (and the `addons/legacyfix/`
folder) and restart. Windows refuses `meta unload` while its parser guard is installed.

## Build from source

Built with [AMBuild](https://github.com/alliedmodders/ambuild) against
`hl2sdk-csgo` and Metamod:Source 1.12, 32-bit, on both platforms. The build pulls
its own pinned copies of the SDK, Metamod and AMBuild — nothing else is needed
but a 32-bit C++ toolchain.

### Linux

A 32-bit GCC/Clang toolchain (`g++ -m32`, multilib). To match the shipped glibc
baseline exactly, build inside the bundled Ubuntu 18.04 image
([`docker/Dockerfile`](docker/Dockerfile)); any recent multilib toolchain also
works for a local build.

```bash
./fetch-deps.sh                        # hl2sdk-csgo, mmsource-1.12, ambuild → deps/
mkdir -p build/linux && cd build/linux
python3 ../../configure.py --enable-optimize && ambuild
# → build/linux/legacyfix_mm/linux-x86/legacyfix_mm.so
```

### Windows

A 32-bit MSVC toolchain (Build Tools or Visual Studio, "x86 Native Tools"
prompt), plus Python and AMBuild (`pip install ./deps/ambuild`).

```bat
fetch-deps.sh
mkdir build\windows && cd build\windows
python ..\..\configure.py --enable-optimize && ambuild
rem → build\windows\legacyfix_mm\windows-x86\legacyfix_mm.dll
```

## Releases (CI)

The build is **not** committed to the repository. The
[`Build patcher`](../../.github/workflows/build-patcher.yml) workflow builds the
Linux `.so` and Windows `.dll` and attaches them, with `legacyfix.vdf`, to the
GitHub release of each version tag (e.g. `git tag v1.4.0 && git push origin
v1.4.0`). It can also be run manually to build and keep the artifacts on the run
without a release.

## Verification status

The message's parser is located by RTTI on both platforms — the MSVC
type-descriptor name on Windows, the Itanium `type_info` name on Linux — each
resolving to **exactly one** message vtable. On Windows the parser slot holds the
expected shared-parser prologue before it is swapped. On Linux the parser's
`cmp eax, <cap>` sits near the top of `ReadFromBuffer` and its `ja` reaches a
return-0 reject, so tightening that one immediate drops an over-long message with
no field write. This was verified against the dedicated-server engine
(`bin/engine.so`) of every shipped build — 2016 and 2018 (`cap 0x3FFFC`), 2019
and 2020 (`cap 0x7FFFC`) and the final 2023 build (`cap 0xFFFFC`) — and against
the 2023 `engine_client.so` / `engine_ds_client.so` (`cap 0x3FFFC`): the RTTI
walk yields exactly one vtable, the size-cap compare is the single match in the
search window, and its `ja` reject is present in each. The cap value varies by
build, which is why the match is on the cap family, not a fixed immediate.

The fix has **not** been exploit-tested against a live malicious client (no public
PoC was run). It is a structural fix derived from the documented bug; treat
"protects against the documented vector" as reasoned, not empirically proven,
until a reproduction is run.

## License

Proprietary — © HvH.gg. See [`../../LICENSE`](../../LICENSE).
