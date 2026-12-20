# Two-pane file manager: design note

Status: all four phases built (navigation, opening, the F3/F4 view/edit split,
the non-destructive F5 copy and F7 mkdir, and the destructive F6 move/rename
and F8 delete; `vedit.c`, the "Two-pane file manager" section, gated by
`VEDIT_FM`). This note records the design
for a Norton/Midnight Commander style twin-panel file manager, added as a new
view inside vedit. It is an engineering document, not user manual text. The
decisions below were settled before writing any code: the manager is a
standalone view (it owns both panels and all its keys, like the art and table
views), the first version does full file operations (copy, move, rename,
delete, mkdir) across the two panels, the keys follow the classic function-key
idiom, and the view is reached by a command, a File menu item, and a function
key.

The command is `:fm`, not `:files`: vi's `:files` already lists the open
buffers (`EX_LS`), so the manager would shadow it. The File menu item is File >
File Manager.

## Why

vedit already opens files, through a single-column browser (`Filepick`, a client
of the `dlg_pick` picker). That browser is modal: it blocks the editor, shows
one directory, and returns one path. It cannot show two directories at once,
cannot copy a file from one place to another, and cannot stay open while you
work. A twin-panel manager covers the jobs the picker cannot: survey two trees
side by side, move and copy between them, make and remove directories, and open
several files into buffers without reopening a dialog each time.

The manager is worth building as a first-class view rather than a bigger dialog
because the view machinery already gives it everything a persistent panel needs:
a buffer slot, a place in the tab strip, F8 to switch away and back, its own key
handler, and its own painter.

## What exists today

Four facts from the source shape the design.

- **Views are per-buffer state with a key seam.** A view is a pointer on
  `Editor` that mirrors the active buffer: `art` (the ANSI grid), `tbl` (the CSV
  table), `vterm` with `kind` (a terminal), and the `hex_view` flag. Each view's
  state is listed in `BUF_STATE_SCALARS` / `BUF_STATE_ARRAYS`, so `buf_save` and
  `buf_load` swap it in and out as buffers change. Every key first passes through
  `edit_view_key`, which, when a view is active, hands the key to that view's
  handler (`hex_key`, `tbl_key`, `art_key`, `draw_key`) and never runs normal
  text editing. A view is compiled out by one gate (`VEDIT_NO_HEX`, `VEDIT_ART`,
  and so on) kept local to that seam.

- **A directory lister already exists.** `Filepick` reads a directory into
  `Fpent` records (name with a trailing `/` on a directory, plus an `isdir`
  flag), sorts directories first then by name (`filepick_cmp`), and walks into a
  directory with `filepick_chdir` through `realpath`. This is the panel-contents
  logic, written once and worth sharing.

- **The VFS has the operations.** `g_vfs` (`struct vfs_ops`) already provides
  `copy` (a reflink where the filesystem supports it, else a byte copy),
  `replace` (rename over a destination), `remove`, `mkdir`, `chmod`, `mktemp`,
  `stat`, and `access`. The manager needs no new system-call layer; it calls
  these.

- **Confirm and entry prompts exist.** `dlg_confirm_yesno(e, msg)` asks a yes/no
  question on the status line; `dlg_prompt_line(e, q, buf, sz)` reads a line of
  text. File operations reuse both rather than inventing a dialog.

## The model

The manager is one view, `Fm`, attached to a buffer the way `art` and `tbl`
attach to theirs: a new pointer `Fm *fm` on `Editor`, added to `BUF_STATE_SCALARS`
so it travels with its buffer. The buffer is synthetic and read-only, named
`*Files*`, with a one-line placeholder `Text` the painter ignores (the same
shape as the help buffer's backing text). While `e->fm` is set, `edit_view_key`
routes every key to `fm_key` and normal editing never runs, so the buffer cannot
be typed into or saved.

The two panels are internal to `Fm`, not vedit's text split. The existing split
(`pv[2]`, `SPLIT_V`, `split_focus`) is built for two *text* buffers and carries
editing state per pane; bending it to hold directory listings would mean
teaching the split framework about a non-text pane. Instead `Fm` holds both
panels itself and paints them into its buffer's screen region. This keeps the
split code untouched and keeps all file-manager state in one struct that one gate
can compile out.

```c
typedef struct fm_entry {
	char		*name;		/* trailing '/' on a directory */
	long long	 size;		/* bytes; -1 for a directory */
	long long	 mtime_ns;
	unsigned	 perm;
	int		 isdir;
	int		 islink;
} FmEntry;

typedef struct fm_panel {
	char		 dir[PATH_MAX];	/* canonical, from realpath */
	FmEntry		*ent;
	int		 n, cap;
	int		 cur;		/* highlighted row */
	int		 top;		/* first visible row (scroll) */
	int		 show_hidden;	/* dotfiles shown */
} FmPanel;

typedef struct fm {
	FmPanel	panel[2];
	int	active;			/* 0 or 1: the focused panel */
} Fm;
```

`FmEntry` carries more than `Fpent` because the panel shows a size and a
directory marker. The directory walk itself (opendir, the hidden-file skip,
`g_vfs->stat` with a dropped entry on failure) is shared with `Filepick`
through `dir_list`, a callback enumerator each caller feeds into its own
record: `Filepick` stores a name with a trailing `/`, the panel stores a bare
name and a size. The ".." entry and the sort stay with each caller, since the
browser keeps ".." as a sorted entry while the panel pins it at the top. The
panel comparison is "directories first, then by name", with ".." pinned at the
top, and a later option for other sort keys (see Open questions).

## Integration points

- **State.** Add `Fm *fm` to `Editor` and to `BUF_STATE_SCALARS`. Add
  `fm_sync(Editor *)` (mirror the active buffer's `fm` into painting state, as
  `art_sync` / `tbl_sync` do) and `fm_detach(Editor *)` (free panels on buffer
  close, called from `buf_close` beside `art_detach` and `tbl_detach`).

- **Key seam.** In `edit_view_key`, before the text path, add

  ```c
  #ifndef VEDIT_NO_FM
      if (e->fm)
          return run_req(e, fm_key(e, seq)) ? VK_QUIT : VK_DONE;
  #endif
  ```

  `fm_key` returns a `Req` so Ctrl-Q, Ctrl-S-on-a-file, and the usual lifecycle
  requests flow through `run_req` unchanged.

- **Entry.** A `fm_open(Editor *, const char *left, const char *right)` builds an
  `Fm` in a fresh buffer (via the same path `buf_open(e, NULL)` takes for the help
  buffer), lists both panels, and sets `e->fm`. It is reached three ways,
  mirroring how other views are reached:
  - the ex command `:fm [dir]`, parsed beside `:terminal` (`:files` stays vi's
    buffer list);
  - a **File > File Manager** menu item (a new `MA_FILES` action);
  - F3 in both built-in personalities, a global intercept in `editor_loop`
    gated on `!e->kb_map` so a custom keymap yields to its own binding; the
    engine exposes it as the `file-manager` action a `[keys]` config can bind.

  The left panel starts in the current file's directory, the right in the same
  place (or `$HOME`); a later refinement remembers the last two directories.

- **Exit.** `Esc` or `q` closes the `*Files*` buffer (`buf_close`) and returns to
  the buffer that was current when it opened, the same return the help buffer
  makes. The manager is an ordinary buffer otherwise: F8 switches away from it
  without closing it, and the tab strip shows it.

- **Config.** A `files.hidden` key seeds `show_hidden`; `files.sort` seeds the
  sort key. There is no `files.view`-on-open flag, because unlike `.ans` or
  `.csv` there is no file type that should open as a manager; it is always
  summoned.

- **Theming.** The panels draw through the chrome palette already used by the
  frame and the picker. Two entry faces live on that palette (`Pal`) and are
  set from a `[theme]` section: `files.dir.fg` for directory entries (bold by
  default, bright white), `files.exec.fg` for executable files (green), and
  `files.mark.fg` for marked entries (bold yellow, winning over the directory
  and executable faces). Executability is read from the permission bits during
  listing. The symlink face the first sketch named is not built: it needs an
  `lstat` the VFS does not yet expose (its `stat` follows the link). The active
  panel's highlighted row uses the reverse-video selection bar.

## Layout and rendering

`fm_render` owns the whole text region, between the top and bottom frame
borders, and divides it into two columns with a one-cell vertical rule between
them (`SPLIT_V` style, reusing the frame's line-drawing glyphs). Below the two
columns it draws a single function-key hint row. The editor's own status line,
below the bottom border, carries transient messages and operation results.

Each panel paints, top to bottom:

- a header: the panel's directory, elided on the left when it is too long to
  fit, so the final path component stays visible;
- the entries, one per row, scrolled by `top` around `cur`: a type marker
  column (`/` directory, `*` executable, `@` symlink), the name (flex width,
  elided with a trailing `~` when too long), and a right-aligned size (`<DIR>`
  for a directory, a human-reading byte count otherwise). The modification time
  is shown only when the column is wide enough to spare it;
- the highlighted row in the active panel uses the selection face; in the
  inactive panel it uses a dimmer face so the eye finds the active side.

When the frame is too narrow for two columns side by side (below the split's
`SPLIT_MIN_COLS`), the manager stacks the panels, active one on top, the same
fallback the text split makes.

The function-key hint row shows the operation legend, abbreviated to fit:
`F3 View  F4 Edit  F5 Copy  F6 Move  F7 Mkdir  F8 Del  Tab Other  q Quit`.

## Keys

The default layout is the twin-panel idiom, so anyone who has used Norton
Commander, Midnight Commander, or FAR is at home.

| Key | Action |
|---|---|
| Up / Down, `k` / `j` | move the cursor in the active panel |
| PgUp / PgDn, Home / End | scroll / jump within the panel |
| Enter | descend into a directory, or open the file into a buffer |
| Backspace, `..` row | go to the parent directory |
| Tab | switch the active panel |
| Space, Insert | toggle the mark on the entry, then step down |
| Ctrl-R | re-list both panels from disk |
| `.` | toggle hidden (dotfile) entries |
| F3 | view the file read-only (open it as a read-only buffer) |
| F4 | edit the file (open it as a normal buffer, leaving the manager open) |
| F5 | copy the entry (or the marked set) to the other panel's directory |
| F6 | move or rename the entry (or move the marked set) |
| F7 | make a directory in the active panel |
| F8, Delete | delete the entry (or the marked set) |
| `q`, Esc | close the manager |

A file operation (F5, F6, F8) acts on the marked entries when the active panel
has any, otherwise on the entry under the cursor, the twin-panel convention. A
bulk operation confirms once, naming the count; a copy still asks per file
before an overwrite. F6 only renames in place for a single target.

The legend keys route through the existing config keymap engine the same way the
built-in personalities do, so a config can rebind them; the function-key layout
is the default binding set, not a hard-coded switch. (Shipping it through the
keymap engine is a small amount of extra plumbing, taken on so the manager is not
an exception to the "every key is configurable" rule.)

## File operations

Each operation acts on the entry under the cursor in the active panel. The
destination for copy and move is the *other* panel's directory, the twin-panel
convention that makes those operations fast: arrange the two sides, then press
one key. Every operation confirms first and reports its result on the status
line, then re-lists the affected panels.

- **Copy (F5).** Confirm `Copy NAME to OTHERDIR?`. Call `g_vfs->copy(src, dst)`;
  when it returns 0 (the host has no copy primitive) fall back to the byte-copy
  path already in the file layer (`file_copy`). A directory copies recursively by
  walking it with the shared lister and copying entries; recursion depth is
  bounded and a failure stops and reports the first error. Refuse to overwrite
  without a second confirm.
- **Move (F6).** Confirm `Move NAME to OTHERDIR?`. Try `g_vfs->replace(src,
  dst)`; if it fails with `EXDEV` (a different filesystem), copy then remove.
  When the source and destination directories are the same, F6 is a rename: it
  prompts for the new name with `dlg_prompt_line` instead.
- **Mkdir (F7).** Prompt for a name with `dlg_prompt_line`, then
  `g_vfs->mkdir(path, perm)` with the VFS default permission.
- **Delete (F8 / Delete).** Confirm `Delete NAME?` (and, for a non-empty
  directory, a sterner second confirm that names the count). A file goes through
  `g_vfs->remove`; a directory is emptied depth-first, then removed. This is the
  riskiest path, so it is the one with the loudest prompt and no bulk form in the
  first version.
- **View (F3) / Edit (F4).** Open the file into a buffer. F3 opens it read-only
  (the synthetic read-only buffer path); F4 opens it editable with `buf_open` and
  switches to it, leaving the `*Files*` buffer in place so F8 returns to the
  manager.

Errors surface as the operation's status message (`cannot copy NAME:
<strerror>`), never as a crash or a silent no-op. A permission-denied `stat`
during listing drops that entry rather than aborting the list, as `Filepick`
already does.

## What this reuses, and what is new

Reused: the VFS
operations, `dlg_confirm_yesno` and `dlg_prompt_line`, the chrome palette and
frame glyphs, the buffer and tab machinery, `buf_open` / `buf_close`, and
`run_req`.

New: the `Fm` state and its two panels, `fm_render`, `fm_key`, `fm_detach`,
`fm_open`, the recursive copy and delete walkers, the `:fm` command, the
`MA_FILES` menu action, and (later) the `[color]` faces for panel entries.

## Phasing

The first version is the full set chosen above, built in this order so each step
is testable on its own:

1. **Panels and navigation (built).** `Fm`, its own lister, `fm_render`,
   `fm_key` for movement, `Enter` (descend a directory or open a file), parent,
   `Tab`, re-list, hidden toggle; entry and exit; the menu item and `:fm`
   command. A usable two-pane browser. Opening a file with `Enter` arrived here
   rather than waiting for F3/F4, since a browser that cannot open a file is of
   little use; the view-vs-edit split of F3/F4 is still Phase 2. The panels use
   the existing content, frame, and bar faces; dedicated `[color]` faces come
   with the later styling pass. Covered by the `fm_navigate` render test.
2. **Open refinements (built).** F3 (read-only view) and F4 (edit) distinct
   from `Enter` (which edits). Both leave `*Files*` open behind the new buffer.
   Read-only is forced only on a freshly opened buffer. Covered by the
   `fm_view_edit` render test.
3. **Non-destructive operations (built).** F7 mkdir, F5 copy (file then
   directory). Copy goes to the other panel's directory, confirms first and
   again before an overwrite, recurses into a tree (`fm_copy_tree`, depth
   bounded), and re-lists the destination. Covered by the `fm_copy` test.
4. **Destructive operations (built).** F6 move/rename, F8 (or Delete) delete,
   with their confirms. Move uses `g_vfs->replace` and falls back to a copy
   then a remove across filesystems; rename-in-place prompts when both panels
   share a directory. Delete recurses depth-first (`fm_remove_tree`, files
   through the VFS, an emptied directory through `rmdir`) and asks a second
   time, naming the count, before a non-empty directory. Covered by the
   `fm_delete` test.

Each step is one commit, version bumped per the project rule, and lands with
tests before the next begins.

Built after the first version: dedicated `[color]` faces for directory and
executable entries, multi-select (tag entries with Space or Insert for a bulk
copy, move, or delete) with its marked face, and the F3 entry key with its
`file-manager` keymap action. Still deferred: a tree view,
filtering by glob, a size/time/extension sort menu, following a symlink to its
target directory (and a symlink face, which needs an `lstat` VFS op), and
remembering the two panels' directories across sessions.

## Testing

The manager is driven through the headless io vtable the test suite already
uses, the same way the terminal and render tests drive the editor. A test builds
a scratch directory tree with the VFS, opens the manager on it, sends keys
through `fm_key`, and asserts on the panel contents and on the filesystem after
an operation (the file copied, the directory gone). The confirm and prompt
helpers read from the scripted input the headless io supplies, so a delete test
drives the `y` as a real keystroke. The visual path (the `run-vedit` screenshot
driver) covers the two-column layout and the active-panel highlight.

## Edge cases and platform notes

- **Symlinks.** A link to a directory shows the `@` marker and the `/` suffix;
  Enter follows it (bounded against a cycle by the realpath canonicalization the
  lister already does). A broken link shows `@` and reports on an attempt to
  open it.
- **The root and empty directories.** The `..` row is suppressed at the
  filesystem root. An empty directory shows only the header and the `..` row.
- **Large directories.** The lister already grows its array geometrically;
  rendering only paints the visible window, so a directory of thousands of
  entries scrolls without a full-array redraw.
- **A VFS without directory operations.** A host whose `g_vfs` lacks `mkdir` or
  `remove` (a restricted embedding) grays those legend keys and reports "not
  supported" rather than calling a null pointer. Navigation and open still work.
- **Windows.** Paths, the drive root, and the backslash separator follow the
  same handling the rest of vedit already applies to `PATH_MAX` paths; the
  manager adds no new path parsing of its own beyond joining a directory and an
  entry name.
- **WASI / browser builds.** These define the view out (`VEDIT_NO_FM`) by
  default, as they do for terminals and tools, because their sandboxed
  filesystem makes a general file manager of little use; the gate keeps the code
  out of those binaries.

## Open questions

- Whether F6 within one directory should rename in place or be disabled in favor
  of a dedicated rename key. The design renames, because that is the least
  surprising result of "move to the same place".
- Whether copy and delete of a directory tree should show progress for a large
  tree, or stay silent until done. The first version stays silent and reports
  the result, matching how a save reports.
- The sort menu's shape once more sort keys exist: a cycling key, or a small
  pick list. Deferred with the feature.
