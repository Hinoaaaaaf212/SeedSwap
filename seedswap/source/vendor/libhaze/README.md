# Vendored libhaze

This copy is based on [`R-YaTian/libhaze`](https://github.com/R-YaTian/libhaze)
commit `9f5467c` (`SendObject: read the trailing zero-length packet before the response`),
itself derived from ITotalJustice's libhaze and Atmosphère's haze. It is GPL-2.0; see `LICENSE`.

SeedSwap-local differences are deliberately small:

- `source/usb_session.cpp`: Switch 2 `usb:ds` interface and endpoint registration, following the
  OunceMTP/libounce command layout.
- `source/threaded_file_transfer.cpp`: keep another completed USB buffer queued, avoid repeatedly
  zero-filling the read vector on the USB hot path, and use explicit worker stack/priority values.
- `source/log.cpp` / `include/haze/log.hpp`: disable the library log and avoid buffered log loss while
  debugging embedded installs.
- Headers not reachable from the responder build are omitted to keep the vendored copy reviewable.

The upstream libhaze work after `9f5467c` is not included here. In particular, its later error-drain,
flush-hook, and large-transfer hardening should be evaluated as a separate dependency update rather than
being mixed into SeedSwap's install feature.
