# CS:GO Legacy Security Patcher

Runtime security patches for the retired CS:GO builds served by the
[CSGO Legacy Downloader](../README.md). These builds predate Valve's fixes for
several publicly documented Source-engine vulnerabilities, so hosting or joining
them is risky. The patcher closes known **server → client** holes at runtime, so
a player does not have to think about it: the launcher injects the patcher before
any engine code runs, the patcher locates each vulnerable function by signature
and neutralises it, then the game starts normally.

Original game files are never modified on disk — all fixes are applied in memory.

## What it currently patches

| ID | Vulnerability | Direction | Status |
|---|---|---|---|
| `challenge-key-overflow` | Unbounded public-key / signature length in the S2C challenge reply (`CBaseClientState::ProcessConnectionlessPacket`) writes past two `char[1024]` stack buffers → stack overflow / RCE from a malicious server. | server → client | **Implemented, signature-validated against the 2016 / 2018 / 2019 / 2020 `engine.dll`.** |
| `splitscreen-slot-oob` | `CSVCMsg_SplitScreen.slot` used as an unchecked array index, then an indirect virtual call through the fetched pointer → reliable RCE from a malicious server (Secret Club disclosure). | server → client | **Implemented, signature-validated against the 2016 / 2018 / 2019 / 2020 `engine.dll`.** |
| `mdl-studiohdr2-oob` | `studiohdr2index` read from a downloaded `.mdl` and used as an unchecked write offset (`CMDLCache::ReadMDLFile` in `datacache.dll`) → out-of-bounds write from a malicious server (Synacktiv disclosure). | server → client | **Implemented, signature-validated against the 2016 / 2018 / 2019 / 2020 `datacache.dll`.** |
| `classinfo-negative-index` | `SVCMsg_ClassInfo` class id checked against the class count with a **signed** upper bound only (`CBaseClient::SVCMsg_ClassInfo`) → a negative id slips through and is used as `classArray + 16*id` → out-of-bounds write from a malicious server. | server → client | **Implemented, signature-validated against the 2016 / 2018 / 2019 / 2020 `engine.dll`.** |
| `decalprecache-count-clamp` | `decalprecache` string-table count (`CNetworkStringTable::GetNumStrings`) is unbounded, but the client decal array it indexes is a fixed 512 entries → a table with more than 512 entries writes out of bounds from a malicious server. | server → client | **Implemented, signature-validated against the 2016 / 2018 / 2019 / 2020 `engine.dll`.** |
| `celt-version-negative-index` | The CELT voice codec (`vaudio_celt.dll`) uses the `svc_VoiceInit` version as an index into its mode table, bounded with a **signed** `version < 4` only → a negative version reads a mode entry from before the table, and its frame size drives a stack overflow in the client (community report: ivg, kinija, mad, wizardballs). | server → client | **Implemented, signature-validated and load-tested against the 2016 / 2018 / 2019 / 2020 / 2023 `vaudio_celt.dll`.** |

### Compatibility fix

Not a security fix: it keeps the old builds playable.

| ID | Problem | Status |
|---|---|---|
| `gc-unsupported-client-logon` | Valve's game coordinator answers a legacy client's logon with `ClientLogonFatalError` code 4 (unsupported client). The 2023 client shows a "CS:GO Legacy Version" notice for it; the 2016 / 2018 / 2019 / 2020 clients don't know the code and show "Account Error: Your game launch configuration doesn't match your account configuration", whose OK button quits the game. | **Implemented, signature-validated against the 2016 / 2018 / 2019 / 2020 `client.dll` and the 2019 / 2020 `client_panorama.dll`; not applicable on 2023. Not yet tested in a live game.** |

### Deliberately deferred

- **Fragment-reassembly info-leak** (`CNetChan::ReadSubChannelData` /
  `CheckReceivingList`, duplicate fragments accepted → uninitialised buffer sent
  back). An information leak, not a memory-corruption primitive on its own.

The **CLC_ListenEvents event-mask over-count** is a server-side bug, so it ships
in the [server plugin](#server-plugin), not this client patcher.

## How the challenge-key fix works

The two `bf_read::ReadBits(dst, nBits)` call sites that fill the fixed key buffers
are redirected to a guard thunk. The guard rejects any transfer larger than the
buffer (`nBits > 1024 * 8`): on reject it marks the source `bf_read` as overflowed
— so the engine aborts the handshake as an invalid packet — and forwards the read
with a length of zero so nothing is written out of bounds. In-range reads are
forwarded unchanged, so legitimate connects are unaffected (real keys are far
under the cap).

The patch is **self-validating**: it only acts if the signature matches exactly
the expected number of call sites and all of them resolve to the same target. On
any mismatch (wrong build, already patched, unexpected bytes) it changes nothing
and reports `NotApplicable`.

## How the SplitScreen fix works

The `CSVCMsg_SplitScreen` message parser (`ReadFromBuffer`) validates the `type`
field but not `slot`, which the handler then uses as an unchecked array index
before an indirect virtual call. The fix replaces the parser pointer in the
message vtable with a guard that runs the original parser and then rejects a
parse whose decoded `slot` is outside `[0, MAX_SPLITSCREEN_CLIENTS)`. A rejected
parse makes the engine treat the packet as malformed and drop it, so the
vulnerable handler never runs. Only a data pointer in the vtable is changed; no
code is modified, and the guard self-validates that the slot currently holds the
expected parser before swapping.

## How the MDL fix works

The model loader uses `studiohdr2index` (read from the `.mdl`) as a write offset
into the loaded model buffer, checking only that it is non-zero. The fix is a
small trampoline at that decision: it keeps the non-zero test and adds a bounds
check that the write (`index + 0x34`) stays inside the model buffer. An
out-of-range index is routed to the engine's existing "model has no studiohdr2"
rejection path, so the model is discarded instead of corrupting memory. Only the
affected datacache module is touched, and the hook self-validates the stolen
bytes before installing.

## How the ClassInfo fix works

The class-id bound is a signed compare that only catches too-large ids, so a
negative id slips through and writes before the array. The fix flips that one
`jge` to an unsigned `jae`, routing negative ids into the engine's existing
"invalid class index" reject. Valid ids are unaffected.

## How the decalprecache fix works

The decal array is fixed at 512 but the index is bounded only by the table's
`GetNumStrings()`. The fix guards that accessor so the `decalprecache` table
never reports more than 512; other tables are returned unchanged.

## How the CELT voice fix works

The codec's `Init` compares the server's version with a signed `jge` against 4.
The fix flips it to an unsigned `jae`, so a negative version takes the codec's
existing init-failure path, the same as a version of 4 or more. Versions 0..3 are
unaffected. The engine maps `vaudio_celt.dll` only when a server sends
`svc_VoiceInit` and may unload it again, so the patcher loads it from the
engine's `bin` folder itself (the engine later gets the same module) and pins it,
which keeps the fixed code in memory for the whole session.

## How the game coordinator fix works

The client's job for `k_EMsgGCCStrike15_v2_ClientLogonFatalError` parses the
message, logs it (`ClientLogonFatalError( %u ): %s`) and copies it into a global
that the main menu reads to show the popup. The patch finds that job through its
one reference to the log string, reads the errorcode field offset from the push
right before it (`0x10`, `0x0C` on 2016), and redirects the following
`MergeFrom` call to a guard. For code 4 the guard returns without copying, so the
global stays empty and no popup appears; every other code is copied as before.
The game then runs without the game coordinator: inventory, loadout and
matchmaking are unavailable, community servers work. The client dll is mapped
after `engine.dll`, so this patch waits for `client.dll` or
`client_panorama.dll` and runs last. A build that knows the code
(`UnsupportedClientLogon` in the dll, the 2023 client) is left untouched.

## Server plugin

The standalone [LegacyFix plugin](https://github.com/HvH-gg/CSGO-LegacyFix)
ships as a **Metamod:Source plugin** for existing CS:GO legacy **dedicated
servers**. Its source is pinned here as a Git submodule under `server/`, and
the downloader's releases include its Linux and Windows ZIPs. Server operators
can install it without the downloader. Its parser fix is:

| ID | Vulnerability | Direction | Status |
|---|---|---|---|
| `listenevents-mask-count` | `CCLCMsg_ListenEvents` event-mask word count is parsed without being clamped to `MAX_EVENT_NUMBER / 32` = 16, but the server copies it into a fixed 16-word bit vector → out-of-bounds write in the server process from a crafted client message. | client → server | **Implemented, structurally validated against the Linux dedicated-server engine (`bin/engine.so`) of the 2016 / 2018 / 2019 / 2020 builds and the final 2023 build, plus the 2018 Windows `engine.dll`.** |

### How the ListenEvents fix works

The receiving (server) side parses the event mask and later copies that many
words into a 16-word vector without a bound. On **Windows**, where the compiler
folds all the message parsers into one shared function, the fix redirects this
message's own parser vtable slot to a guard that runs the real parser and caps
the decoded word count at 16. On **Linux**, where each message has its own
parser, the fix instead tightens the parser's existing length check — a
`cmp eax, <cap>` against a generic serialized-size cap — down to this message's
real maximum (66 bytes = tag + len + 16×4), so an over-long event mask takes the
parser's own reject path and the engine drops the message. The cap value varies
by build (`0x3FFFC` / `0x7FFFC` / `0xFFFFC` observed), so the patch matches the
cap *family* (`0x000?FFFC`) and requires a single unambiguous match. Both leave a
normal packed message untouched; neither adds code on a hot path. The Linux
limit can reject valid unpacked or mixed encodings with at most 16 words.

### Building and installing the plugin

Built with AMBuild against `hl2sdk-csgo` / Metamod:Source 1.12 (both platforms,
x86). Run `git submodule update --init patcher/server` from the downloader root,
then from `patcher/server`:

```bash
./fetch-deps.sh                       # hl2sdk-csgo, mmsource-1.12, ambuild into deps/
mkdir -p build/linux && cd build/linux
python3 ../../configure.py --enable-optimize && ambuild
```

(The `Build patcher` CI builds the Linux `.so` and Windows `.dll` and attaches
them to each version-tag release.) Install under the server's `csgo/` folder:

- `addons/legacyfix/bin/legacyfix_mm.{so,dll}`
- `addons/metamod/legacyfix.vdf`

Like the client patcher it self-validates against the live binary and reports
`NotApplicable` on any build it does not recognise, so it never blocks server
start.

## Verification status

All four shipped builds (2016 / 2018 / 2019 / 2020) are validated:

- `challenge-key-overflow`: a per-build candidate signature matches **exactly
  twice** in each `engine.dll`, and both call sites resolve to the same
  `bf_read::ReadBits`. 2018/2019/2020 share one signature; 2016's two key buffers
  sit at a different stack displacement (the `lea` low byte is `0xD4`, not `0x34`),
  so it has its own candidate. Both buffers stay `0x400` apart on every build, so
  the `char[1024]` cap is correct throughout.
- `splitscreen-slot-oob`: a per-build parser prologue matches **exactly once**, and
  the parser pointer is found in the message vtable(s). The field offsets the guard
  reads (`slot` at object+12, has-bits at object+24, bit 2) are identical on all
  four builds; only the prologue shape differs (2016 aligns the stack), so it has
  its own signature.
- `mdl-studiohdr2-oob`: one hook signature matches **exactly once** in every
  `datacache.dll`; the stolen bytes, the write/reject branch targets and the OOB
  store on the write path all match across builds, and the buffer-size argument the
  bounds check reads (`[ebx+4]`, from `mov ebx,[ebp+0x10]`) is the same on all four.
  No per-build signature is needed.
- `classinfo-negative-index`: one signature (`mov edi,[ebx+0x10]; cmp edi,[esi+disp];
  jge`) matches **exactly once** in every `engine.dll`; only the count-field
  displacement differs and is wildcarded, so no per-build signature is needed. The
  byte flipped (the `jge` → `jae` condition) is confirmed present on all four builds.
- `decalprecache-count-clamp`: one constructor signature matches **exactly once** in
  every `engine.dll` and yields the `CNetworkStringTable` vtable; on all four builds
  slot 2 is `GetTableName`, slot 3 is `GetTableId` (`8B 41 04 C3`),
  and slot 4 is `GetNumStrings`. The guard calls the original accessors.
  The constructor signature and table-id stub validate the layout before patching.
- `celt-version-negative-index`: the codec `Init` (`cmp eax,4; jge` followed by
  `mov [esi+0x10],eax; lea eax,[eax+eax*2]`) is byte-identical in the
  `vaudio_celt.dll` of 2016 / 2018 / 2019 / 2020 / 2023 and matches **exactly once**
  in each. Load test with each build's `vaudio_celt.dll` + `tier0.dll`: the patch
  applies, the engine-style `LoadLibraryEx` returns the same handle, the module stays
  mapped after repeated `FreeLibrary`, and the byte reads `jae`. On the community's
  already-patched DLL it reports `AlreadyApplied`.
- `gc-unsupported-client-logon`: the log string and its single `push` reference,
  the `push dword ptr [ecx+disp8]` errorcode push before it and the
  `Clear` + `MergeFrom` sequence after it are found in the 2016 / 2018 / 2019 /
  2020 `client.dll` and the 2019 / 2020 `client_panorama.dll`; `MergeFrom` is
  `__thiscall` with one argument (`ret 4`) in each. The 2023 `client.dll` has
  `UnsupportedClientLogon` and is skipped. The guard is unit-tested (codes 0–5
  and 1000, both field offsets, stack balance). Not yet tested in a live game.
- `listenevents-mask-count` (server plugin): the message's parser is located by
  RTTI on both platforms — the MSVC type-descriptor name on Windows, the Itanium
  `type_info` name on Linux — each resolving to **exactly one** message vtable.
  On Windows the parser slot holds the expected shared-parser prologue before it
  is swapped. On Linux the parser's `cmp eax, <cap>` sits near the top of
  `ReadFromBuffer` and its `ja` reaches a return-0 reject, so tightening that one
  immediate drops an over-long message with no field write. Verified against the
  dedicated-server engine (`bin/engine.so`) of every shipped build — 2016/2018
  (`0x3FFFC`), 2019/2020 (`0x7FFFC`), final 2023 (`0xFFFFC`) — and the 2023
  `engine_client.so` / `engine_ds_client.so` (`0x3FFFC`): one vtable, one size-cap
  compare in the window, `ja` reject present. The cap value varies by build, so
  the match is on the cap family (`0x000?FFFC`), not a fixed immediate.
- A single `csgo-patcher.dll` covers every build: each patch tries its candidates
  and applies the one that matches; an unrecognised binary matches none and is
  reported `NotApplicable`, untouched.
- The scanner, guard logic (including bounds edge cases) and patch targeting are
  all validated against the real binaries of all four builds; the guard decision
  logic is unit-tested.
- The fix has **not** been exploit-tested against a live malicious server (no
  public PoC was run). It is a structural fix derived from the documented bug;
  treat "protects against the documented vector" as reasoned, not empirically
  proven, until a reproduction is run.

## Building

32-bit MSVC toolchain required (the guard thunk uses x86 `__declspec(naked)`
inline assembly). From this folder:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A Win32
cmake --build build --config Release
```

Outputs:

- `build/Release/csgo-patcher.dll` — the patcher
- `build/Release/csgo-patched-launcher.exe` — the injecting launcher

### Releases (CI)

The build is **not** committed to the repository. The
[`Build patcher`](../.github/workflows/build-patcher.yml) workflow compiles both
files and attaches them to the GitHub release of each version tag (e.g.
`git tag v1.4.0 && git push origin v1.4.0`); it can also be run manually to build
and keep the artifacts on the run without a release. `download-game.ps1` fetches
them from the newest release that carries them when they are not already present
next to the script or in a local build, so a plain checkout still installs the
patcher.

## Installing into a downloaded build

`download-game.ps1` does this automatically. For a game folder installed any other
way, each release carries `csgo-patcher.zip` with both files and an `INSTALL.txt`.
To do it by hand: copy both files into
the game folder (next to `csgo.exe`) and start the game with
`csgo-patched-launcher.exe` instead of `csgo.exe`. The launcher forwards any extra
arguments to the game and always adds `-steam -insecure`. It writes a
`csgo-patcher.log` next to the executable recording which patches applied.

## Layout

```
client/src/
  scan/pattern.*        IDA-style signature scanner
  sys/module.*          loaded-module image lookup (engine.dll / engine .so)
  sys/memory.*          scoped page unprotect, code writes, call redirection
  sys/rtti.*            locate a class vtable by RTTI (MSVC + Itanium)
  sys/proc_maps.*       /proc/self/maps parsing (Linux)
  sys/log.*             file + debugger logging (Windows) / stderr (Linux)
  patch/patch.h         IPatch interface + apply result
  patch/registry.*      patch registry (client set + server set)
  patches/              one translation unit per concrete fix
  dllmain.cpp           injected entry point (waits for engine.dll, applies)
launcher/src/main.cpp   suspended-start + inject + resume (Windows client)
server/
  src/plugin.*          Metamod:Source plugin (applies the server patch set)
  AMBuildScript         cross-platform (Win .dll + Linux .so) plugin build
  configure.py          AMBuild configuration
  fetch-deps.sh         hl2sdk-csgo / mmsource-1.12 / ambuild
  legacyfix.vdf         Metamod plugin manifest
```

The client patcher (CMake, Windows) and the LegacyFix server plugin (AMBuild,
both platforms) build independently. The server source lives in the pinned
`patcher/server` submodule.
