# fm1-usb-stick

Read files from a USB stick in your own [fm1-base](https://github.com/charlesvestal/fm1-base) firmware for the
M-VAVE FM-1. The code comes from the MDJ firmware.

> Unofficial community code, not made, endorsed or supported by M-VAVE. Flashing replaces the unit's firmware:
> back up the stock firmware first. Use at your own risk.

## What is here

| Path | What | Licence |
| --- | --- | --- |
| `src/msc.c` | USB mass storage (Bulk-Only Transport, SCSI reads), over transport calls you supply | MIT |
| `src/fat_ro.c` | Read-only FAT16 / FAT32: MBR, GPT or none; long names; directories; file reads | MIT |
| `src/fm1_stick.c` | The two above on the FM-1's USB host: mount, then use the `fat_*` calls | MIT |
| `patches/felucca-bsp.patch` | The mass-storage class in felucca-bsp's USB host (it also carries USB audio cue groundwork) | MPL-2.0 |
| `patches/fm1-base.patch` | The `usb_host_msc` build setting, plus MDJ's other fm1-base changes (Bluetooth scan fixes, the volume knob's boot reading, host simulator helpers) | MPL-2.0 |
| `tests/` | PC tests with a simulated stick | MIT |

For the same support as clean patches on the current felucca-bsp and fm1-base, see [`upstream/`](upstream/).

## Add it to a firmware

1. Get fm1-base at the version the patches are made for, and apply them:

   ```sh
   git clone --recursive https://github.com/charlesvestal/fm1-base
   cd fm1-base
   git checkout c8e05997ce970875038156d2bbd69e712eac1543
   git submodule update
   git apply ../fm1-usb-stick/patches/fm1-base.patch
   git -C bsp apply ../../fm1-usb-stick/patches/felucca-bsp.patch
   ```

2. In your app's `fm1.toml`:

   ```toml
   usb_host = true
   usb_host_msc = true
   usb_audio_in = false     # required: with USB audio on, the patched driver does not compile
   usb_audio_out = false
   ```

3. Copy `src/` into your app (here as `stick/`) and include it:

   ```c
   #include "stick/msc.c"
   #include "stick/fat_ro.c"
   #include "stick/fm1_stick.c"

   static fm1_stick stick;
   static int mounted;

   /* once, at start */
   plat_usb_host(1);

   /* in the main loop */
   if (mounted && !fm1_stick_present())
       mounted = 0;                                    /* pulled out */
   else if (!mounted && fm1_stick_present())
       mounted = fm1_stick_mount(&stick) == FM1_STICK_OK;  /* after a failure, wait before retrying */

   if (mounted) {
       uint32_t size, cluster;
       if (fat_stat(&stick.fat, "/TRACKS/song.mp3", &size, &cluster) == 0)
           fat_read(&stick.fat, cluster, size, 0, buffer, sizeof buffer);
   }
   ```

**Keep a way back to device mode.** While the port is a USB host, a computer cannot see the FM-1, so you cannot
install over USB. MDJ skips `plat_usb_host(1)` when REC is held at power-on.

For audio, read ahead into your own buffer and use `fat_read_h` with one `fat_hint` per open file.

## Limits

- Read only. No writing.
- FAT16 and FAT32 with 512-byte sectors. No exFAT or NTFS.
- One logical unit.
- Reads are synchronous: call from the main loop, never from the audio interrupt.
- A transfer error, or a stick that stops answering for about half a second, ends the USB session; the driver
  enumerates again, and you mount again.
- Names outside ASCII are listed with `?`. To open such a path with `fat_stat`, build those characters with
  `FAT_FOLD_EXACT` (see `fat_ro.h`).

## Tests

On Linux or WSL with a C compiler, `python3`, `dosfstools` and `mtools`:

```sh
make
```

The storage code has run in MDJ on FM-1 units. `src/fm1_stick.c` is a trimmed version of MDJ's wiring written for
this repository: it passes the PC tests, and has run on an FM-1 with the driver in `upstream/`.

## Credits

The stick support runs on other people's work:

- **Adrien Tibi** (Recursive Field Instruments) and **Kerem Kilic** (Ellic Studio): the USB host in felucca-bsp,
  ported from [Melodee](https://github.com/keremimo/melodee). The mass-storage class here is added on top of it.
  See `NOTICE` in felucca-bsp.
- **Leo Kuroshita** (Hügelton Instruments): [felucca-bsp](https://github.com/hugelton/felucca-bsp), the board
  support package.
- **Charles Vestal**: [fm1-base](https://github.com/charlesvestal/fm1-base), the platform layer and build tools.

The patches change files from those two projects. Their authors have not reviewed or endorsed these changes.

## Licences

`src/` and `tests/`: MIT (`LICENSE`). `patches/`: changes to MPL-2.0 projects, under MPL-2.0
(`LICENSE-MPL-2.0.txt`).
