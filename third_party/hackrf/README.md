# libhackrf

`libhackrf/src/hackrf.c` and `hackrf.h` from [HackRF](https://github.com/greatscottgadgets/hackrf),
release tag `v2026.01.3` (commit 1cfe7dfe98d333450217d50e3f3a1ad0702e000f), `host/libhackrf/src/`
only: no tools, firmware or build files.

Licence: the two source files carry the BSD-3-Clause notice of Great Scott Gadgets in their
headers (quoted in `app/src/main/assets/notices/hackrf.txt`); the HackRF repository as a whole is
under the GPL, version 2 ([COPYING](COPYING), from the same tag).

## Changes against upstream

Two, both marked `[pocketspectra]`:

- Control requests (`libusb_control_transfer`) give up after `HACKRF_CONTROL_TIMEOUT_MS`, one
  second, instead of upstream's timeout 0 (wait for ever): a HackRF that stops answering makes
  a setting fail instead of hanging the app's thread. The four requests that already had a
  timeout keep theirs.
- One function: `hackrf_open_by_fd(int fd, hackrf_device**)` opens the device behind the USB file
  descriptor that Android's UsbManager grants, as rtl-sdr's `rtlsdr_open_fd` does. Android allows
  no USB device discovery, so the library's libusb context is made with
  `LIBUSB_OPTION_NO_DEVICE_DISCOVERY`, the descriptor is wrapped with `libusb_wrap_sys_device()`,
  and the rest is upstream's own `hackrf_open_setup()`.

Nothing else is changed; to update, copy the two files of a newer release and make both changes
again.

Pocket Spectra only receives: it calls none of the library's transmit functions (see
`app/src/main/cpp/hackrf_sdr.h`; the host test `tests/run_all.sh engine` checks it).
