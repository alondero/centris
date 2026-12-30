# 3. Read archives, disk images and icons as they are found

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

Originals come as segmented archives, hybrid discs and icon formats with several variants, and the original may be deleted after extraction.

## Decision

Extraction accepts the variants below instead of asking for a normalised source.

- `ensure_inputs` (`centris/extract.py`): When the source has already been extracted and the original is no longer around, the extracted copy stays in use.
- `hfs_partition` (`centris/formats/archive.py`): The partition map counts in the block size of its own entries, which is 512 or a CD's 2048.
- `cooked_sectors` (`centris/formats/archive.py`): A disc copied sector by sector keeps 2352 bytes per sector, so nothing inside is where a volume or partition map says. Only the 2048 data bytes of each count. `MacContainers.java` does the same on an Android device.
- `_expand` (`centris/formats/archive.py`): Discs hold archives and archives hold disk images, so containers are opened until none is left. What cannot be read stays in the list as the file it is.
- `_join_stuffit_segments` (`centris/formats/archive.py`): The first segment is also the installer application, so its own files keep a folder of their own.
- `_decode_rgb24` (`centris/icon.py`): Uncompressed ARGB or XRGB pixels; a zero padding byte means XRGB.
- `_decode_icns` (`centris/icon.py`): 24-bit RGB elements override the indexed/1-bit versions of the same size. Without an 8-bit mask, fall back to the 1-bit mask from the matching 1-bit icon element.

## Consequences

An already extracted copy keeps a project buildable without its original.
