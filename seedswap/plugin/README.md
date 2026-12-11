# seedswap-sig

SeedSwap's signature patch plugin for kaiHEN 20261201.1 and newer. kaiHEN starts it from
`SD:/kaihen/plugins/seedswap-sig.nso`; SeedSwap puts it there when Add to HOME needs it.

It patches FS with libkaihen's `kaihen/patch.h`. That needs FS's process handle. SeedSwap gets it from HEN
(`henGetFilesystemProcess`, kaiHEN 20261201.1 and newer) and gives the plugin a copy each time it starts. The
plugin doesn't ask HEN itself: that goes through RO, and RO and HEN can end up waiting for each other, which
hangs the console.

`seedswap-wake` (`source/wake.c`, `SD:/kaihen/plugins/seedswap-wake.nso`, put there with `seedswap-sig`) does
that instead, so SeedSwap needn't be opened after each kaiHEN start. It is a separate process: it waits until
HEN has written LayeredFS's status file (HEN calls RO while it installs LayeredFS), asks HEN for FS's process
once, gives it to `seedswap-sig` as SeedSwap would, writes `SD:/kaihen/seedswap-wake.txt` and exits. It
patches nothing and never opens `ro:dmnt` (RO allows four sessions, and LayeredFS needs one). Opening SeedSwap
still works if it didn't.

What it changes (found by bytes, `source/sig.c`):

- FS opens NCAs whose header fails its fixed-key signature check.
- A Switch 2 program's save mounts without a signed block in its extra data.
- When SeedSwap marked a program NCA's header (`SIGCMD_CV_*` in `source/sigcmd.h`), FS gives Loader the
  signature and header hash in the mark (a host game's, or the dump's original) instead of the header's own.
  Loader always checks them against the key in `main.npdm`.
- A Switch 2 game dumped in the Switch 1 format opens as Switch 2 content.

- Applet guard (`source/guard.c`, kaiHEN issue 41): while any RomFS mod is mounted, LayeredFS's hook runs for
  every RomFS open on the console, and the software keyboard, error and controller applets and the HOME menu
  can freeze in it. FS's three hooked RomFS opens now skip the hook when the RomFS belongs to a system program
  (program IDs below 0x0100000000010000, and the 0x04 equivalents); games keep their mods. It needs
  LayeredFS's hooks to be there and FS 23.0.1, and does nothing otherwise. RomFS mods for system programs
  (themes, for example) don't load while it's on.

The last two signature patches and the applet guard run as small programs in unused gaps of FS's code.

Files: `SD:/kaihen/config/seedswap-sig.txt` (`on`/`off`, set by SeedSwap),
`SD:/kaihen/config/seedswap-applet-guard.txt` (`off` turns the applet guard off; it's on otherwise),
`SD:/kaihen/seedswap-sig-status.txt` (what it did, and where FS's process came from).

Build: `bash plugin/build.sh` in `seedswap/`, with Docker and the ounce-devkit image (`../README.md`). It
downloads libkaihen from kaiHEN's 20261201.1 release and checks it. SeedSwap's build includes the
`seedswap-sig.nso` and `seedswap-wake.nso` it makes.
