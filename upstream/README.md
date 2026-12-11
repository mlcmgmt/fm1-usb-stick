# Patches for upstream

The stick support as two commits for the current upstream projects, without the other MDJ changes that
`../patches/` carries (those stay: they are what the MDJ firmware is built from).

| Patch | Applies to | What |
| --- | --- | --- |
| `felucca-bsp.patch` | [felucca-bsp](https://github.com/hugelton/felucca-bsp) `eb01a61` | `FELUCCA_USB_HOST_MSC`: bulk-only mass storage on the USB host, off by default, with tests |
| `fm1-base.patch` | [fm1-base](https://github.com/charlesvestal/fm1-base) `146c05c` | `usb_host_msc` in `fm1.toml`, `USBH_MSG_MSC` |

```sh
git am felucca-bsp.patch   # in felucca-bsp
git am fm1-base.patch      # in fm1-base, then move bsp to a commit with the first
```

The driver is the transport only. SCSI and FAT are in `../src/` (MIT).

## Checked

- felucca-bsp's `tests/run_usb_host_tests.sh` passes, with a new `host-msc` mode: a stick in the SIE model.
- A test app with `../src/` builds for the FM-1 with `usb_host_msc` and USB audio in and out all on.

## Not checked

- This version of the driver has not run on a unit. MDJ runs an earlier one, on an older felucca-bsp.
- USB audio and a stick are never active together (one port: device or host).
- The host simulator has no stick, so an app calling `msc_host_*` needs its own stand-in there.
- With the option off the driver should behave as before, though the hub scan and session start were
  rearranged. The existing tests pass.
