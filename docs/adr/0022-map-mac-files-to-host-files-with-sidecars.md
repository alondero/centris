# 22. Map Mac files to host files with sidecars

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

Mac files have two forks, Finder data and case-insensitive names, and their paths use colons.

## Decision

The data fork is an ordinary host file. The resource fork and Finder data live in hidden sidecars. Shared code works on host primitives (`plat_fs_*`).

- `runtime/file.c`: The File Manager is platform-neutral code over host files:
  - Volume reference numbers map to host directories. The game's data folder is the default volume (-1), and further directories can be mounted, including by name (a host directory with that name under the data folder is used when one exists).
  - Working directory reference numbers (-100 and below) name a directory on a volume.
  - Every host file is a data fork. Its resource fork is in a hidden `.<name>.rsrc` sidecar and its Finder information in `.<name>.macfinder`.
  - Catalog metadata, directory IDs, file IDs, Finder information and lock bits are tracked so that System 7 high-level and low-level calls agree with one another.
  - Host operations that depend on the platform go through `plat_fs_*`, which the Win32 and POSIX hosts implement.
- `path_clean_copy` (`runtime/file.c`): Host paths arriving from native dialogs or game hooks may mix separators. Normalise the separators before comparing paths or using one as an ID-cache key.
- `resolve_existing` (`runtime/file.c`): Resolve an existing host path component by component, matching case like HFS.
- `open_fork` (`runtime/file.c`): Opening a second access path for exclusive write or an already-written fork fails with opWrErr, returning the existing reference as System 7 does.
- `sharing_error` (`runtime/file.c`): The deny modes of PBHOpenDeny and PBHOpenRFDeny hold against every other access path to the same fork, and a conflict fails with afpDenyConflict. An ordinary open that a deny mode forbids fails with permErr. An ordinary open that can write, other than a shared one, counts as denying writes to a deny-mode open.
- `open_fork` (`runtime/file.c`): A missing sidecar is a virtual empty resource fork; the first write creates it.
- `rsrc_fork_missing` (`runtime/rsrc.c`): A host file is never read as its own resource fork, even when its data looks like one. The runtime would otherwise read, and later write, resources over a program's data. The build has never written files like that; one placed by hand is named in the log with the way to convert it.
- `stream_direction` (`runtime/file.c`): C update streams need a positioning operation when input changes to output, and a flush plus positioning when output changes to input. The Mac File Manager has no such rule, so keep the direction of the last operation and insert the required transition here.
- `do_write` (`runtime/file.c`): Every write is flushed to the host before the call returns, because many programs check only FSWrite and a full disk otherwise shows up when the buffer is flushed, after the program was told its save succeeded. The cost is one host call for each write: on Linux 0.5 to 0.7 µs instead of 0.3 µs for a sequential write of up to 512 bytes, and no clear difference from 4096 bytes up or when each write sets its position, which flushed already. Nothing is forced to the disk with `fsync`: the host reserves the space when it accepts the write, and waiting for the disk would cost milliseconds. Flushing keeps the stream's read buffer, which an unbuffered stream would lose.
- `do_write` (`runtime/file.c`): When the host takes only part of a write, the rest is written again until the host takes nothing. Only that last attempt reliably says why: after a partial write, a C library on Windows may leave `errno` unset or meaningless.
- `abandon_unwritten` (`runtime/file.c`): After a failed write, `ioActCount`, the mark and the end of file are what the host holds, and the stream is reopened on the same descriptor. C libraries differ in whether a stream keeps the bytes it could not write; kept bytes would reach the file later, after the program had been told they were not written. A failed write is reported once: FSClose and FlushVol then succeed, as the program may have made room or given the file up.
- `stream_lost` (`runtime/file.c`): When the stream cannot be reopened after a failed write, as when the host has no descriptors left, every read, write, positioning and length call on that path gives ioErr until the program closes it. Without the mark, a path with no stream would look like an empty resource fork.
- `host_write_error` (`runtime/file.c`): A host without room gives dskFulErr: a full disk, a quota, a limit on file size, or a failure without an `errno`, which a C library on Windows gives for a short write. Any other failure to write, flush, close or grow a file gives ioErr. FlushFile, FlushVol and FSClose pass on what the host reports then, such as a network disk that checks space on closing; FlushVol answers only for its own volume, and a failed FSClose still closes the file.
- `open_fork` (`runtime/file.c`): A file that the host lets the program only read, opened with fsCurPerm, is open for reading, so a write gives wrPermErr.
- `do_mount_volume` (`runtime/file.c`): Mounting an unknown volume name maps a host directory of that name under the data folder, when there is one.
- `t_FSDispatch` (`runtime/file.c`): For PBCatMove, `ioNewName` is the destination directory (or NIL), not a rename.
- `t_HighLevelFSDispatch` (`runtime/file.c`): FSpCreateResFile returns nothing; its errors are reported through ResError.
- `do_lock_range` (`runtime/file.c`): Ranges are locked as on a shared volume, between the access paths of one run; other programs on the host do not see them. A range that another path holds gives fLckdErr for a lock, a read, a write or a SetEOF that crosses it, and nothing is transferred. Overlapping the path's own range gives afpRangeOverlap, which is how a program finds out that locks work. An empty range is accepted, since Inside Macintosh gives paramErr only for a negative count, and crosses nothing.
- `open_fork` (`runtime/file.c`): Several paths may hold a fork open with fsRdWrShPerm, or with deny modes that allow it. These two kinds may share a fork, and their paths are unbuffered, so that each sees what the others wrote.
- `new_file_id_reference` (`runtime/file.c`): A file ID reference is kept in the last four bytes of the 32-byte `.macfinder` sidecar, so it follows renames and moves and outlives the run. These IDs start at 0x01000000, apart from the IDs that `id_for_path` hands out afresh in each run; otherwise an ID saved by an earlier run could name a different file. The last ID given is kept in `..macfinder` in the volume's root, the sidecar of an empty name, which no Mac file can own. An ID is therefore never given twice, even when its file is deleted, cannot be read or lies beyond the search list. IDs end at 0x7FFFFFFF: a stored value outside the range counts as no reference, and creating one after the last fails with ioErr. A file's catalog ID changes to its reference when one is created. PBExchangeFiles leaves references with the names, as on a Mac.
- `search_catalog_from_pb` (`runtime/file.c`): PBCatSearch reads the volume's tree once, folder by folder in name order, and resumes in that list. Eight interrupted searches keep their lists, and the position record names the list it belongs to, so searches can alternate and a changed tree cannot shift a position. Items deleted since are skipped, items added since are not seen, and items the program renames or moves are followed. A position whose list is gone, or belongs to another volume, gives catChangedErr with no matches, as Inside Macintosh documents for a position that may be invalid. Its first field is then cleared, so that continuing starts the search again instead of guessing a place. The list stops at 65535 entries, which also ends a loop of host links. The time limit is ignored.
- `set_volume_info` (`runtime/file.c`): What PBSetVInfo sets, including the software lock, lasts for the run. The lock covers the File Manager and what the Resource Manager writes, the overlay of the program's own file included; the error is vLckdErr, before anything changes on disk.
- `build_path_ex` (`runtime/file.c`): Missing folders are made only on an unlocked volume, because they would otherwise appear before the caller can refuse. Renaming a locked volume fails too, except through PBSetVInfo, which is what unlocks it.
- `t_FSDispatch` (`runtime/file.c`): Calls that need a server fail as Inside Macintosh documents for a volume without them: paramErr for directory access, extFSErr for volume mounting. `pb_get_vol_parms` announces only file IDs and PBCatSearch.
- `file_save_dialog` (`runtime/file.c`): The suggested name may hold characters the host does not allow, "/" above all, which would name a folder, so it is cleaned first.
- `open_resource_file` (`runtime/rsrc.c`): References are offsets in the table of 94-byte file control blocks. The first block, reference 2, is the System file's, and programs that check for it refuse to write there.
- `plat_fs_*` (`runtime/runtime.h`): Host file-system primitives used by the platform-neutral File Manager (runtime/file.c). Paths are host paths; results are OSError values (noErr, fnfErr, permErr, ...).
- `test_hfs_and_fsdispatch` (`tests/runtime_file_test.c`): PBMakeFSSpec uses ioMisc (offset 28) as the FSSpec pointer.
- `new_alias` (`runtime/alias.c`): An alias record has the layout of version 2, with the full path in its extended data. Directory numbers do not survive a restart, so the path is what finds the target; if it fails, a file of the same name beside the file the search starts from is taken and the record is updated. The path of a folder may end in a colon; the name is the part before it.

## Consequences

Files stay readable by host tools. Moving or renaming one outside the runtime leaves its sidecars behind.
