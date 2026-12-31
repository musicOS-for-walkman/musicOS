# musicOS RFCs

Lightweight design documents for non-trivial architectural changes in `musicOS`.

## When to Write an RFC

Write an RFC before implementing changes that affect any of the following:

- Cross-process IPC / SHM wire layouts or lifecycle contracts
- Public MIT SDK (`libmusicos_frontend.a`) or wire (`libmusicos_wire.a`) APIs
- Core audio, mixing, power/suspend, or dual-boot state machines
- Buildroot packaging, OTA, or open-source compliance boundaries

Skip RFCs for routine bug fixes, internal refactors, or single-frontend visual adjustments.

## Lifecycle

- `Draft`: Under design review; not yet approved for implementation.
- `Accepted`: Design agreed; ready for implementation.
- `Implemented`: Shipped in `main`; live protocol details have been folded into [docs/frontend-protocol.md](../frontend-protocol.md) and the RFC is frozen as historical context.
- `Superseded`: Replaced by a newer RFC.

## Index

| ID | Title | Status |
| --- | --- | --- |
| [0001](0001-frontend-sfx-shm.md) | Generic Frontend SFX PCM SHM Channel | Implemented |
| [0002](0002-frontend-custom-settings.md) | Third-Party Frontend Custom Settings & Declarative Schema | Implemented |
| [0003](0003-optional-codec-addons.md) | Clean Public Base Rootfs & Local Optional Codec Addons | Implemented |
| [0004](0004-generic-dsp-providers.md) | Generic Audio DSP Providers | Implemented |
| [0006](0006-large-libraries.md) | Libraries of up to 50,000 Tracks | Implemented |
| [0007](0007-queue-origin.md) | Reading Back Where the Queue Was Started | Draft |
| [0008](0008-device-sync-requests.md) | Sync Requests from the Device | Draft |
