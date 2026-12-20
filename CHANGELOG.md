# Changelog

All notable changes to vedit are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

The release number lives in `version.mk` and is bumped on every commit: the
patch level at least, or the minor level for a big change or one that breaks
the config file format. A release build stamps the git description onto the
number, so `vedit --version` on an untagged checkout reads like
`1.6.1-dev-gfce3eef`. Each tagged release also carries full notes in its
annotated tag (`git tag -n99 v1.6.0`), which is what the release page shows.

## [1.48.11] - 2026-12-20

### Changed
- Pascal and BASIC number literals now use a distinct color instead of
  sharing the string color, so numbers and strings read apart.

## [1.48.10] - 2026-12-20

### Added
- Syntax highlighting for Pascal (`.pas .pp .pascal .lpr .dpr`) and BASIC
  (`.bas`), following the skjegg dialects. Kobold Pascal (`.kp`) uses the
  Pascal grammar. Pascal colors the brace, parenthesis-star, and line
  comment forms, single-quoted strings with the doubled-quote escape, and
  `$` hex literals. BASIC colors upper-case keywords, double-quoted strings,
  and both the `'` and `REM` comment forms; `REM` is a comment only on a word
  boundary, so keywords such as `REF`, `REMOVE`, `REPEAT`, and `RETURN` still
  highlight.

## [1.48.8] - 2026-12-20

### Fixed
- `buf_open` now registers the initial buffer as slot 0 before opening another
  one, instead of orphaning its text. The command-line editor was unaffected
  (`vedit_run` already registers slot 0 first), but an embedding host that
  opened a buffer before `vedit_run` leaked the initial buffer. Clears the
  AddressSanitizer leaks the test suite reported.

## [1.48.7] - 2026-12-20

### Added
- `F3` opens the file manager from both built-in personalities. It is also a
  first-class keymap action, `file-manager`, so a custom `[keys]` config can
  bind it to any key; the F3 default yields to a config's own binding.

## [1.48.6] - 2026-12-20

### Added
- File manager: multi-select. `Space` or `Insert` tags the entry under the
  cursor (and steps down); `F5` copy, `F6` move, and `F8` delete then act on the
  whole tagged set, confirming once and naming the count. With nothing tagged
  they act on the entry under the cursor as before. Tagged entries draw in a
  dedicated marked face (bold yellow by default), themed with `files.mark.fg`.

## [1.48.5] - 2026-12-20

### Added
- File manager: panel entries now carry a type color. Directories draw in a
  dedicated face (bold, bright white by default) and executable files in their
  own face (green by default). A theme recolors them with the `files.dir.fg`
  and `files.exec.fg` keys in a `[theme]` section.

## [1.48.4] - 2026-12-20

### Changed
- The file manager and the file browser now share one directory walk
  (`dir_list`), instead of each carrying its own copy of the opendir, hidden
  file skip, and stat loop. No change in behavior.

## [1.48.3] - 2026-12-20

### Added
- File manager: `F6` moves the highlighted entry into the other panel's
  directory, or renames it in place (prompting for the name) when both panels
  show the same directory. `F8` (or `Delete`) removes the entry. Both confirm
  first, and a non-empty directory asks a second time, naming how many items it
  holds, before it and everything in it goes. A move across filesystems falls
  back to a copy then a remove; a delete recurses depth-first.

## [1.48.2] - 2026-12-20

### Added
- File manager: `F5` copies the highlighted entry into the other panel's
  directory, and `F7` makes a directory in the active panel. Copy asks before
  it starts and again before it overwrites an existing name, copies a whole
  directory tree recursively, and re-lists the destination panel afterward.
  Both report their result on the status line.

## [1.48.1] - 2026-12-20

### Added
- File manager: `F3` views the highlighted file read-only and `F4` opens it for
  editing, each distinct from `Enter` (which still edits). Both leave the
  `*Files*` buffer open behind the new one, so `F8` returns to the manager. The
  read-only flag is forced only on a freshly opened buffer, never on a file
  already open for editing.

## [1.48.0] - 2026-12-20

### Added
- A two-pane file manager, reached with `:fm` or File > File Manager. It opens
  in its own `*Files*` buffer with two directory panels side by side. Move with
  the arrows or `j`/`k`, `Tab` switches the active panel, `Enter` descends into
  a directory or opens a file into a buffer, `Backspace` goes up, `Ctrl-R`
  re-lists, `.` toggles hidden files, and `q` closes it. This is the first phase
  (navigation and opening); file operations come next. Compiled out with
  `-DVEDIT_NO_FM`. See `docs/design/file-manager.md`.

## [1.47.15] - 2026-12-19

### Fixed
- The `wasm` and `web` builds compile again. The help and tutorial buffers had
  been gated behind `VEDIT_NO_TOOLS` along with the external-tool commands, so
  a build without tools failed on an undeclared `dlg_help`. The shared
  read-only-buffer helpers now sit outside that gate.

## [1.47.14] - 2026-12-19

### Added
- The command line takes more than one file. The first opens in the view and
  each later one opens in its own buffer, so `vedit a.c b.c c.c` starts with
  three buffers and the tab strip across the top. The extra files open once
  the screen is up, so each can still prompt for swap recovery.

## [1.47.6] - 2026-10-27

### Added
- Configurable keymaps. F2 cycles a list of keymap modes set with
  `[keys] modes = ...`, and a config file can define its own mode by binding
  keys under `[keys "name"]`. A custom mode joins the F2 cycle as an equal of
  the built-in EDIT and vi modes.
- `[include]` config directive to merge another config file at that point.
- A WordStar keymap ships as `examples/wordstar.conf`: the cursor diamond, the
  Ctrl-K / Ctrl-Q / Ctrl-O prefixes, persistent blocks, numbered markers,
  overtype, scroll-by-line, a word-wrap toggle, center-line, and left and
  right margins that feed reflow.
- A simpler Emacs keymap ships as `examples/emacs.conf`.
- Per-keymap help: a mode carries its own F1 help text in its config file
  (`[keys "name"] help = ...`), so a personality is a single-file install.
- `veditmin`, a reduced build for embedding in a host that does not need the
  full feature set. New `VEDIT_NO_*` gates compile out the hex view, draw
  mode, swap files, reflow, themes, tags, the table view, and syntax
  highlighting; the text editor, the vi keys, and search stay in.
- The file browser's `File:` line expands a leading `~` to the home directory.
- The file browser shows a clickable breadcrumb bar of the current directory's
  path. It shows at most the five deepest levels, each capped at ten columns
  (truncated with an ellipsis), and clicking a segment changes into it.
- The command language gains four dialog verbs that return what the user chose:
  `ask` (a line prompt), `confirm` (yes/no), `choose` (a list), and `pick-file`
  (the file browser). Each blocks and resumes the program, so a program can read
  a value with `set x [ask "Name: "]`.
- The command language gains an `if COND { THEN } else { ELSE }` conditional.
  The condition is any value (a non-empty, non-`0` string, or a non-zero number,
  is true), so a dialog verb reads as a condition, and the untaken branch does
  not run. A condition may also compare two operands, `if A OP B { ... }`, with
  `=`, `==`, `!=` as text and `<`, `<=`, `>`, `>=` as numbers.
- The command language gains the boolean combinators `not`, `and`, and `or`
  over truthiness, and `cmp A OP B` to use a comparison as a value, so compound
  conditions such as `if [and [cmp $n < 10] [confirm {ok?}]] { ... }` work.
- The command language gains loops: `for VAR START END { BODY }` counts a
  variable over a range, and `while { COND } { BODY }` and `until { COND }
  { BODY }` repeat on a re-evaluated condition.
- The command language gains an `expr` verb: an arithmetic expression evaluator
  with `+ - * / %`, comparisons, `&& || !`, parentheses, and the functions
  `abs`, `int`, `mod`, `min`, and `max`, so a loop can advance a counter with
  `set i [expr $i + 1]`. The evaluator is standalone, ready to serve a future
  spreadsheet formula engine (see `docs/design/expr-and-spreadsheet.md`).
- The table view evaluates formulas. A cell starting with `=` is an arithmetic
  expression over A1-style cell references, shown computed in the grid while the
  file keeps the `=` text as plain CSV. Errors show as `#DIV/0!`, `#REF!`,
  `#CYCLE!`, or `#ERR!`. The `table.formulas` config turns it off.
- Table formulas take ranges: `A1:B3` names a block of cells, and the functions
  `SUM`, `AVG`, `COUNT`, `MIN`, and `MAX` fold a range (or plain numbers) into a
  value, so `=SUM(A1:A10)` totals a column. Function names are case-insensitive.
- Table formula references are relabeled when a row or column is inserted or
  deleted, so a formula keeps pointing at the same cells. A reference to a
  deleted cell becomes `#REF!`, and a range straddling a deletion shrinks.
- Sorting the table relabels single-cell formula references so they follow
  their cells to the sorted rows. Ranges are left alone, since the aggregate
  functions do not depend on order.
- Pasting rows into the table relabels the formula references in the rest of
  the sheet, so they keep pointing at their cells as the paste pushes rows
  down. A formula copied from the table and pasted elsewhere, whether a whole
  row or a single cell, has its own references shifted by the distance it moved
  across rows and columns (a relative paste); one pushed off the top or left
  edge becomes `#REF!`. A single formula pasted from outside the table keeps its
  text as written (grid-shaped external text pastes as a range instead, below).
- Cutting and pasting, whether rows or a single cell, is a move: a formula that
  referenced a cut cell follows it to where it lands instead of breaking, and a
  cut formula keeps its own references. The reference reads `#REF!` between the
  cut and the paste, while the data is in flight.
- The table view copies, cuts, and pastes a whole column. In a vi keymap `yc`
  copies the current column and `dc` cuts it; `p` and `P` paste it right and left
  of the cursor. The ex commands `:colcopy`, `:colcut`, `:colpaste`, and
  `:colpaste!` and the Edit menu do the same. Pasting inserts the column and
  shifts the references in the rest of the sheet right, and a copied column's own
  formulas shift by how far it moved across columns, so they point at cells in the
  same relative place; a reference pushed off the left edge becomes `#REF!`.
- The table view selects a rectangle of cells and copies, cuts, or pastes it. A
  vi `v` toggles a visual block that the cursor motions extend, and Shift with the
  arrow keys selects a block in either keymap. Ctrl-C copies the block, Ctrl-X
  cuts it (blanking the cells), and Ctrl-V pastes it, overwriting the cells at the
  cursor and growing the grid if it runs past the edge. A copied block's formulas
  shift their references by how far the block moved on both axes, so they point at
  cells in the same relative place; one pushed off the top or left edge becomes
  `#REF!`.
- Grid-shaped text pasted into the table from an external source (tabs between
  columns, newlines between rows) spreads across cells as a rectangle instead of
  dropping into the one cell at the cursor. With no recorded source, its top-left
  is taken as cell A1 and its formulas shift by the paste coordinates, the same
  relative shift an internal range paste makes. Plain single-line text still goes
  into the one cell, literally.
- The command language gains a `menu TITLE LABEL BODY ...` verb: it lists the
  labels and runs the chosen entry's program, so a keymap can build its own menu
  with no change to the editor.

### Changed
- View and mode key dispatch is centralized, and the grid-view render path is
  a single dispatch.
- Reflow indents its output to the configured left margin.
- An unqualified `[include]` path (a bare or slashed name) now resolves against
  the config directory rather than the including file's directory. An
  explicitly relative `./` or `../` path still resolves against the including
  file, and an absolute path is still used as given.
- A leading `~` in a config path value (`edit.swapdir`, `edit.backupdir`,
  `tags.file`, `cc.file`, an `[include]` path) expands against `$HOME`.
- The aarch64 Linux release tarball ships `gvedit` alongside `vedit`, as the
  x86_64 tarball already does.

## [1.6.0] - 2026-10-16
- WebAssembly builds: a headless `wasm32-wasi` binary (`make wasm`) and a
  browser build on emscripten and xterm.js (`make web`).
- The find prompt edits in place, with a caret and search history.
- Outgoing mail can attach files, and received parts can be saved.
- The event loop is a stack of modal frames.

## [1.5.0] - 2026-10-10
- Two text panes with `:split` and `:vsplit`.
- Paragraph re-wrap: the `gq` operator and `textwidth`.
- VCS diff against HEAD or a revision with `:diff`.
- A Powerline style for the status line, and mail replies and delivery.

## [1.4.1] - 2026-10-08
- The complete manual, split into chapters, plus a GitHub Pages site.
- Quit asks about every modified buffer; `:symbol`; smaller fixes.

## [1.4.0] - 2026-10-08
- gvedit, the editor in its own window (SDL3), with a Windows cross build.
- A Windows port: mingw build, Win32 console backend, ConPTY terminals.
- A thin file layer over file descriptors; swap as a base plus an edit
  journal; files are mapped rather than read whole into memory.
- Version control: branch and change mark in the status bar, a file-history
  picker, read-only diffs, blame, and a commit buffer.
- Mail: an alpine-style reader and composer. Mouse support. A Date picker.

## [1.3.0] - 2026-10-06
- A table view for CSV and TSV, with grid editing, sorting, and column fit.
- An art view for color text art (`.ans`), with glyph and color palettes.
- A terminal pane under the text buffer; repost a terminal's output into a
  buffer. JavaScript and HTML grammars, and grammars that embed another.

## [1.2.0] - 2026-10-06
- Build commands run in a terminal buffer.
- CI jobs for cross, static, no-terminal, and macOS builds.

## [1.1.1] - 2026-10-06
- Open the menu bar from a terminal with Ctrl-W m.

## [1.1.0] - 2026-10-06
- Terminal buffers on a PTY (`VEDIT_TERM`), built by default.
- vi marks, the jump list, registers, and keyboard macros (`q`, `@`).
- `--version`, a man page, a getting-started guide, and a format-on-save hook.
- Swap files, backups, and atomic save. Crash-flush of dirty buffers.
- Markdown syntax highlighting; context-sensitive menus.

## [1.0.0] - 2026-10-04
- First release: the single-file terminal text editor, with the EDIT keys, the
  vi personality, syntax highlighting, color-depth handling, and draw mode.

[1.47.6]: https://github.com/OrangeTide/vedit/compare/v1.6.0...v1.47.6
[1.6.0]: https://github.com/OrangeTide/vedit/compare/v1.5.0...v1.6.0
[1.5.0]: https://github.com/OrangeTide/vedit/compare/v1.4.1...v1.5.0
[1.4.1]: https://github.com/OrangeTide/vedit/compare/v1.4.0...v1.4.1
[1.4.0]: https://github.com/OrangeTide/vedit/compare/v1.3.0...v1.4.0
[1.3.0]: https://github.com/OrangeTide/vedit/compare/v1.2.0...v1.3.0
[1.2.0]: https://github.com/OrangeTide/vedit/compare/v1.1.1...v1.2.0
[1.1.1]: https://github.com/OrangeTide/vedit/compare/v1.1.0...v1.1.1
[1.1.0]: https://github.com/OrangeTide/vedit/compare/v1.0.0...v1.1.0
[1.0.0]: https://github.com/OrangeTide/vedit/releases/tag/v1.0.0
