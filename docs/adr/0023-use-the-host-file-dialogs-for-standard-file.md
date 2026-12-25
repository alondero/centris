# 23. Use the host file dialogs for Standard File

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

Programs add their own dialog items and filters to Standard File.

## Decision

The host dialog replaces every variant. Replies are filled in the way the variant defines.

- `t_Pack3` (`runtime/file.c`): SFPPutFile and SFPGetFile add a dialog of the program's own and its filter. The host's file dialog takes the place of any dialog.
- `ppc_fill_std_reply` (`runtime/file.c`): Enhanced Standard File returns a real volume reference and parent directory ID in the embedded FSSpec (unlike the original SFReply's working-directory reference).
- `ppc_fill_std_reply` (`runtime/file.c`): A file at the root of its volume always reports directory ID 2, regardless of how the host path's separators were written.

## Consequences

A program's own dialog items and file filters do not appear.
