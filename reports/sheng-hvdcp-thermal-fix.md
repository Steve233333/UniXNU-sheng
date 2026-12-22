# Sheng HVDCP thermal-gate fix (2026-12-23)

Branch: `codex/sheng-hvdcp-thermal-fix`

Commit: `35e718f4` (`fix(power): unblock HVDCP step-up under charge thermal control`)

## Root cause

After the official Sheng charging thermal controller was enabled, normal
operation reports thermal levels 3–14.  In the captured device run the
controller reported level 8 at about 36 C and level 7 after cooling.  The older
HVDCP step-up code treated every thermal level above 1 as an emergency and
returned before requesting a higher input-current limit.  The corresponding
`hvdcp` diagnostic showed `icl_tries=0` and `backoff=0`, confirming that no
step-up was attempted.

## Change

`package/ShengBattmgr.c` now:

- keeps the existing 15–45 C battery-temperature guard and VBUS 7–10 V guard;
- treats the reported ADSP maximum thermal level as the backoff ceiling rather
  than the obsolete `thermal > 1` condition;
- still requests the saved baseline and latches `backoff` when the maximum
  thermal level, battery overtemperature, or VBUS fault is observed.

`package/tests/battmgr_host.c` now reproduces the real normal levels 7/8 and
still verifies:

- 1.6 A → 2.0 A → 2.4 A → 2.7 A step-up under normal thermal levels;
- return to the saved 1.6 A baseline at reported maximum level 15;
- no further escalation after that backoff;
- return to baseline on a >45 C battery temperature and on VBUS sag.

## Host verification

- `battmgr_host`: PASS, 20,926 checks.
- `charge_thermal_host`: PASS, 227 checks.
- `charge_policy_host`: PASS.
- `charge_auth_host`: PASS.
- Battery source-contract checks: PASS, 31 tokens.
- C++17 charge-header compile check: PASS.

The scripts that hard-code `-fsanitize=address,undefined` could not run in this
host session because even a trivial empty ASan program hung in the runtime.
The same production sources and complete assertion suites were built at `-O1`
with warnings as errors and without the sanitizer runtime; no sanitizer pass is
claimed for this run.

## Test image

Artifact directory:
`/Volumes/Untitled/sheng-local-build-20261222/artifacts/hvdcp-fix-20261222`

- `boot-8gb-4k-hvdcp-fix.img`
  - 71,102,464 bytes
  - SHA-256 `ddf02cf70c794f7515dab0b3de2d0ba34bdabaff1e5f07a259beea223609933a`
- `payload.packed`
  - 70,582,272 bytes
  - SHA-256 `47dd922fb8d5b62d78fadb8bac72cc53c71a83cf415c64dbf7c11fa671684a4b`
- Raw payload image SHA-256:
  `7e912a0232e27b599dded446f4daef9121f34f0ab384c7d4e449265ce095c229`
- Raw prelinked kernel SHA-256:
  `644929cfcfe4cc74f721d0988cf83dca181a6a058cbc92dab05a2704326d313e`
- Payload kernel after entry/panic probe and seal:
  `b3880c95bdd5514e8a297b3910548c1632570fbc44615c461c8015b1fc1fd75c`
- Reused verified UEFI FD SHA-256:
  `edac994e1edb1e682cf399c25adedbfa47ebc96af55950d169a5c68a6480013f`
- Runtime/GPU addon SHA-256:
  `54e50b27f410a112c674852e96b5ae1113029d29352065de6b350632b9b35648`
- Owner trust SHA-256:
  `5c87710b187a1131491cd3d4931ebcacefb53100f44c5bacdd5cab472cf8d6ee`
- Preserved Data seed SHA-256:
  `05d8b9a52a096236366173985a4db65adcee56468ed19225e70ed4164ff8cecf`

The boot image was independently unpacked and its embedded FAT payload was
decoded; `kernel.macho`, `kernel.macho.gpuaddon`, `kernel.macho.trustcache`,
and `scratch-data.img` all matched the expected hashes.  User data was not
regenerated.  The prior runtime addon and verified UEFI firmware volume were
reused; only kernel/payload/boot were rebuilt.

The external build tree's `patch-xnu-entry-probe.py` was temporarily extended
to accept assembler NOP padding for the 0xa36-byte panic screen.  That workaround
exists only in the local build tree and is not part of the device commit.

## Device validation pending

The image has not been booted or measured on hardware yet.  Next step:
temporarily boot or update `boot_b`, connect the existing 120 W charger through
the current A-to-C cable, and observe whether:

- `hvdcp: icl_tries` becomes non-zero;
- `charger: icl` reads back above 1.6 A toward 2.0 / 2.4 / 2.7 A;
- actual USB input power rises toward at least 20 W without a VBUS sag,
- temperature, disconnect, or thermal backoff faults.
