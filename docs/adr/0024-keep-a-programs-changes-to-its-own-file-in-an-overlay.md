# 24. Keep a program's changes to its own file in an overlay

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

Programs write serial numbers, preferences and scores into their own resource fork, which is embedded in the executable here.

## Decision

Changes go to an overlay resource file in the data folder, merged over the embedded fork at the next start. The embedded fork itself is read-only.

- `APP_REF` (`runtime/file.c`): A fixed reference number stands for the program's own resource file, as `CurApRefNum` says.
- `app_file` (`runtime/file.c`): The Mac opens an application's resource fork before starting it and leaves the reference number in CurApRefNum. Programs measure or read their own file through it, to check that nothing altered them, so it answers as an open, read-only file holding the embedded fork.
- `rsrc_init` (`runtime/rsrc.c`): The Resource Manager combines the embedded fork, host-made "System file" resources and classic Mac resource files the program opens. What the program adds, changes or removes in its own file goes to the overlay, a resource file in the data folder that is merged over the embedded fork at the next start.
- `written_to` (`runtime/rsrc.c`): Reference 1, the application, is written to its overlay.
- `rsrc_loaded_data` (`runtime/rsrc.c`): An application resource the program changes stops being a view of the embedded fork.
- `t_SetResAttrs` (`runtime/rsrc.c`): Attributes are saved only with a changed resource, as on a Mac.
- `open_named_resource_file` (`runtime/rsrc.c`): Opening the program's own file by name finds it already open.
- `sync_entry_from_handle` (`runtime/rsrc.c`): A resource got with loading off has an empty handle. That is not an empty resource: its size and data still come from the file.
- `change_loaded_copy` (`runtime/rsrc.c`): WritePartialResource also updates a copy in memory. A Mac leaves that copy alone, but here changed handles are written back when the file closes, which would undo the partial write.
- `map_is_read_only` (`runtime/rsrc.c`): While `mapReadOnly` is set nothing is written, neither to an opened file nor to the overlay, and the calls that write at once answer `resAttrErr`. Changes stay in memory and are written if the program clears the attribute before the file closes.

## Consequences

Deleting the overlay restores the original resources.
