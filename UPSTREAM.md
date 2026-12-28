# Upstream lineage

LUNA contains modified source from the following projects:

| Component | Upstream | Base revision |
| --- | --- | --- |
| Frontend | `https://github.com/pcm720/nhddl` | `89141d470ea2e0a2f81ad485874869f057bca082` |
| Backend | `https://github.com/rickgaiser/neutrino` | `4c95d56713e32536aa4dc2a45e440cd6efa2d7bb` |
| MMCE module | `https://github.com/ps2-mmce/mmceman` | `0e78d1b35c71d1ee43b880c433586d830249b6f0` |
| OPL game-core source | `https://github.com/ps2homebrew/Open-PS2-Loader` | `3e3f34e9f94b058f7fd5b13727cb86e94fd3b35d` |
| Experimental PSXCore | `https://github.com/dnunezx/PSXCore` (private) | `a0c931f8d9672a53fc0a0ff5118ed139cc0c44b2` |

The base revisions above document the original upstream lineage.
LUNA [imported the frontend into this repository](https://github.com/dnunezx/LUNA/tree/8e0f40d2fd3b6755fa2fa683d15d18fdb028e184/luna)
from source revision `7f11600df96d82b78e1bc5ac4842d66d1ceb182c`.
Its [credits](luna/README.md#credits-and-source-attribution) and [license](luna/LICENSE)
remain alongside the source. Each LUNA commit now includes its frontend.
`tools/dependencies.json` pins the independent checkouts at `luna/iop/mmceman/`,
`neutrino/`, `opl/` and `psxcore/`. Neutrino uses `master` and OPL uses `opl-luna`.
PSXCore's license and third-party notices remain in its own checkout.
User-supplied POPS firmware is not distributed with LUNA.
PSXCore is reference-only and must never be edited in this workspace. LUNA passes its existing CLI arguments to the
standalone ELF. Runtime/storage changes are maintained in PSXCore independently
of frontend integration.
LUNA builds a small set of OPL's EE and IOP game-core payloads separately.
The frontend selects OPL's ATA, general block-device, or file-handle payloads
for ATA/APA HDD, USB, MX4SIO, iLink, MMCE, and UDPFS games. MMCE and UDPFS
share Neutrino's transport drivers through their file-handle interface.
Neutrino remains the default runtime. Neutrino's controller hooks, game
patches, and disc-emulation modules also include OPL-derived code.
That code, the VMC formatter, and artwork lineage retain their source notices
and AFL-3.0 license in `LICENSES/NHDDL-AFL-3.0.txt`.
Both forks rename the private in-memory IOPRP device to avoid colliding
with PCSX2 HostFS.

LUNA's original code and modifications are attributed to:

**Danny Nunez (dnunezx) 2026**

Existing source-level copyright, attribution, and license notices are retained.
Files copied verbatim from upstream remain attributed only to their upstream
authors. Files modified for LUNA carry an explicit LUNA modification notice.
