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
- `stream_direction` (`runtime/file.c`): C update streams need a positioning operation when input changes to output, and a flush plus positioning when output changes to input. The Mac File Manager has no such rule, so keep the direction of the last operation and insert the required transition here.
- `do_mount_volume` (`runtime/file.c`): Mounting an unknown volume name maps a host directory of that name under the data folder, when there is one.
- `t_FSDispatch` (`runtime/file.c`): For PBCatMove, `ioNewName` is the destination directory (or NIL), not a rename.
- `t_HighLevelFSDispatch` (`runtime/file.c`): FSpCreateResFile returns nothing; its errors are reported through ResError.
- `file_save_dialog` (`runtime/file.c`): The suggested name may hold characters the host does not allow, "/" above all, which would name a folder, so it is cleaned first.
- `open_resource_file` (`runtime/rsrc.c`): References are offsets in the table of 94-byte file control blocks. The first block, reference 2, is the System file's, and programs that check for it refuse to write there.
- `plat_fs_*` (`runtime/runtime.h`): Host file-system primitives used by the platform-neutral File Manager (runtime/file.c). Paths are host paths; results are OSError values (noErr, fnfErr, permErr, ...).
- `test_hfs_and_fsdispatch` (`tests/runtime_file_test.c`): PBMakeFSSpec uses ioMisc (offset 28) as the FSSpec pointer.
- `new_alias` (`runtime/alias.c`): An alias record has the layout of version 2, with the full path in its extended data. Directory numbers do not survive a restart, so the path is what finds the target; if it fails, a file of the same name beside the file the search starts from is taken and the record is updated. The path of a folder may end in a colon; the name is the part before it.

## Consequences

Files stay readable by host tools. Moving or renaming one outside the runtime leaves its sidecars behind.
