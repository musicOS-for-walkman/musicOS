# touch60 — Replacement Touchscreen Delivery Module

`touch60.ko` replaces the built-in Sony 3.10.26 touchscreen driver (`himax-hx8526-icx` / `synaptics-icx`) at runtime, preserving IC power/protocol handling while fixing input delivery bottlenecks:

| Stock Driver | `touch60.ko` |
|---|---|
| Drops the first frame after any ≥ 30 ms gap (`IGNORE_PERIOD`) | Delivers every frame; flushes one frame on resume to clear IC INT |
| WM1A `synaptics_icx` drops 1 of every 4 frames (75% rate) | Delivers 100% of frames |
| Relies on `finger_num == 0` plus a 30 ms fallback delayed work | Releases immediately on `finger_num == 0` with no 30 ms workqueue |
| EINT only | **EINT by default** (auto-detects `pdata` layout); optional `poll_ms=16` fallback |

`touch60` does not alter touch IC hardware scan rate — it stops the kernel from discarding or delaying frames already captured by the controller.

- **License**: GPL-2.0-only (derived from Sony `himax_hx8526_icx.c` / `synaptics_icx.c`, Copyright 2015–2017 Sony Corporation).
- **Verified hardware**: NW-WM1A (`synaptics-icx`, raw `959×1707`, EINT verified). NW-ZX300A (`himax`) remains untested.

## Key Hardware Findings (NW-WM1A)

1. **MTK I2C length limit**: full 31-byte `i2c_transfer` fails with `-EINVAL` (`non-WRRD transfer length is not right`). `touch60` uses Sony's non-DMA fallback (`mt_i2c_master_send/recv` in 1–5 byte chunks).
2. **Runtime `ts_icx_platform_data` layout mismatch**: the stock WM1A kernel inserts an extra 4-byte field compared to Sony's OSS headers, shifting `xrst_gpio`, `irqflags`, and `max_x/max_y`. `touch60` detects the layout at runtime via the `init` function pointer offset (and supports explicit overrides via `eint_flags`, `xrst_gpio`, `max_x`, and `max_y`).
3. **Initial INT flush**: calls `touch60_flush()` right after EINT registration and on resume so edge-triggered interrupts arm reliably.

## Build

```sh
cd musicOS/kernel/touch60
./build.sh
```

Environment overrides: `KERNEL_SRC`, `KERNEL_OUT`, `CROSS`, and `OUT`. Produces `touch60.ko` (matching `3.10.26 SMP preempt mod_unload ARMv7`) and the `touchinfo` helper.

### Module Parameters

| Parameter | Default | Description |
|---|---|---|
| `poll_ms` | `0` | `0` = EINT; `> 0` = polling interval in ms (e.g., `16` for 62.5 Hz fallback) |
| `eint_flags` | `0` | Override EINT trigger flags (`2` = `EINTF_TRIGGER_FALLING`; `0` = auto from `pdata`) |
| `xrst_gpio` | `-1` | Override reset GPIO (`-1` = auto from `pdata`) |
| `max_x` / `max_y` | `0` | Raw touch bounds (`0` = from `pdata`; pass explicitly on WM1A via `touchinfo`) |
| `rot180` | `-1` | `-1` = auto per IC (inverted on Himax, normal on Synaptics) |
| `reset_on_probe` | `1` | Reset and wake touch IC on probe |
| `debug` | `0` | Log EINT/frame activity every 50 events |

## Deployment & Rollback

Stop the player UI before swapping the touchscreen driver (it opens `/dev/input/event1` once at startup), then run `deploy.sh` (or enable the toggle under `Settings → About → Advanced → Input`, which triggers `apply.sh` on boot before the UI opens `event1`).

> **Important rollback rule**: **never re-bind the built-in stock driver.** Its `remove()` destroys its static workqueue without clearing the pointer, so rebinding will kernel-oops. To roll back cleanly, unload `touch60` and reboot:
> ```sh
> rmmod touch60 && reboot
> ```
> (`rollback.sh --reboot` automates this.)

Ensure ADB or wireless SSH is available before testing, since touch is the only pointer input on the player.

## Files

- `touch60.c` — kernel module source
- `touchinfo.c` — reads `EVIOCGABS` bounds from stock `/dev/input/event1`
- `Makefile` / `build.sh` — out-of-tree build
- `deploy.sh` / `apply.sh` / `rollback.sh` — runtime deployment and safe rollback scripts
