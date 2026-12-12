# KvantOS 3.5.3 — ghost-restore fix for maximized windows

December 12, 2026. **BIOS/i386** and **UEFI/x86-64**.
Published 3.5.0, 3.5.1 and 3.5.2 releases remain unchanged.

## New in 3.5.3: maximized-window restore no longer leaves ghosts

The 3.5.2 release introduced resizable and maximizable windows (all 8 edges and
corners drag to resize, a third caption button for maximize/restore, double-click
on the caption and Alt+Enter to toggle maximize, desktop icons opening on double
click). Dragging a maximized window by its caption or border restores it first,
like Windows does — but the restore was committed *before* the damage snapshot
was taken, so the pre-restore geometry never got repainted. On the fresh desktop
this left a staircase of stale title bars, duplicated stacked windows and
diagonal ghost strips.

The damage snapshot is now taken *before* the pending grab is committed, so both
the pre- and post-restore geometries are repainted and the affected region is
restored from the desktop cache. Verified in the host visual regression harness:
the maximized-restore drag scenario leaves zero stale pixels (previously
hundreds of thousands of stray pixels). No other behavior changed.

## Features carried over from 3.5.2

Window chrome is Windows-like instead of fixed-size: all 8 edges/corners drag to
resize (min 240×160, clamped to the desktop), a third caption button (maximize/
restore) sits next to min/close, the caption double-click and Alt+Enter toggle
maximize, and dragging a maximized window restores it before resizing or moving.
Desktop icons open only on a double click (single click selects). Text-clipping
fixes cover term/sysmon/settings/widget_check/files/store/app_user/panel banners
in EN and RU. Window chrome only: the shared ARGB8888 surfaces in ABI4 protocol2
are still fixed at 420×300 and clipped, not stretched.

## Carried over from 3.5.1

3.5.0 failed release acceptance and was never published; its tag is unchanged.
3.5.1 separates E820/VBE firmware buffers and the protected-mode stack from the
direct loader's kernel/app bounce area, fixes mem_upper, and reserves boot modules
before page-table allocation.

- Read-only `/proc`: CPU, PMM memory, uptime/ticks and kernel-task status.
  Use `cat /proc/meminfo` or `cat /proc/0/status`.
- IRQ-protected scheduler metadata copies and bounded task-ring traversal;
  fix task_count nontermination on a ring of dead tasks.
- Opt-in experimental ABI4 protocol2 shared ARGB8888 surfaces. The client
  writes back; COMPLETE publishes it as read-only front.
- Reference-counted frame ownership, alias protection, immutable final release,
  CPU alpha blending and `pixels32.kapp` / `pixels64.kapp` CPL3 demos.
  Q exits; F deliberately writes front to exercise user page-fault cleanup.

## Limits and compatibility

Surfaces are currently **420×300**, clipped rather than resized with the window.
This is not a performance claim. Dynamic kernel modules are **not implemented**.

Proc entries describe kernel tasks, not POSIX processes. VFS has no per-open
snapshot yet: read the entire file in one call for consistent contents.
ps/mem/Monitor and ring3 file services have not migrated to procfs.
Bare RAMFS cat, trusted ABI2/3 and ABI4 protocol1 remain supported; protocol2
requires explicit format2 opt-in. Breeze remains the desktop theme. Existing
FAT/WAL write policy and USB/AHCI/NTFS restrictions are unchanged.

The implementation uses ToaruOS architectural ideas, not incorporated upstream
source. ToaruOS is NCSA-licensed; see `docs/PROCFS-SHM-MODULES.ru.md` for provenance.

## Release acceptance

Publication is gated on tagged-source builds, host ASan/UBSan tests, image
validation, BIOS/UEFI CD/USB boot, desktop, procfs, CPU isolation, shared surfaces
(including front-write refusal and frame cleanup), protocol1 compatibility,
and quick GPT/NTFS host checks.

This is not physical-hardware qualification or a performance claim.

## Artifacts

- `kvantos-3.5.3.tar.gz` — distribution, images, kernels, apps, SDK and demos;
- `kvantos-3.5.3-source.tar.gz` — tagged sources;
- `kvantos.iso`, `kvantos-direct.iso`, `kvantos-floppy.img`, `kvantos-disk.img`;
- `kvant.bin`, `kvant64.bin`, `kvantefi.efi`, `esp.img`;
- `pixels32.kapp`, `pixels64.kapp` — experimental shared-surface demos;
- `kvantos-3.5.3-SHA256SUMS.txt` — SHA-256 checksums.
