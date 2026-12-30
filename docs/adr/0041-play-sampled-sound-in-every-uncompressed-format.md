# 41. Play sampled sound in every uncompressed format

Status: accepted. Recorded 2026-12-30.

## Context

Sampled sound reaches the Sound Manager in `'snd '` resources and buffers, whose header comes in three forms, and in AIFF and AIFF-C files that it plays from disk.

## Decision

- `sound_from_header`, `sound_from_aiff` (`runtime/sound_format.c`): Every source is reduced to one description of its samples, which is converted to the host's format when it is played.
- `sound_from_header`, `set_sample_size` (`runtime/sound_format.c`): An AIFF file can hold samples of any size up to 16 bits, because its format puts the bits at the top of whole bytes, so 12 bits play as 16. No such rule was found for a sound header, which must say 8 or 16.
- `start_file_play` (`runtime/sound.c`): The whole file is read when it starts. The buffer that a program offers is not used, and the program may close the file at once.
- `end_file_play` (`runtime/sound.c`): The completion routine runs when an asynchronous play ends for any reason: at its end, through SndStopFilePlay, because another sound replaces it or because the channel goes. A sound that replaces it has already started when the routine runs. One page of Inside Macintosh says that SndStopFilePlay prevents the call; the page about writing the routine says it does not, and is the more detailed.
- `start_file_play` (`runtime/sound.c`): A channel that still plays a buffer or has commands waiting answers channelBusy. Inside Macintosh lists the error without saying when it comes; this takes it to mean what SndChannelStatus calls busy.
- `set_encoding` (`runtime/sound_format.c`): Compressed sound, including MACE, is refused and named in the log. A file gives badFileFormat, and a buffer is skipped.

## Consequences

MACE sound stays silent. The step tables of its decoder would have to come from a source this library can use.
