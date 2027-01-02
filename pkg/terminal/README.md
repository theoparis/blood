# terminal

Terminal cell model, diff frame encoder, streaming input decoder, capability probing, and
synchronous host layer (`namespace terminal`; depends on `ansi` and `ui.tokens`, with no
dependency on `pkg/ui`).

On macOS and Linux, host wait/wake/winsize live in `std/rt/term_exit/host.blood` and abnormal-exit
cleanup lives in `std/rt/term_exit/` (zero POSIX C). On Windows, `win_console.blood` calls
`kernel32` directly and pairs with `std/rt/term_exit/win_exit.blood` for abnormal-exit console and
VT restoration (zero Windows C).

## Architecture and key files

| Area | Files | Main public items |
|---|---|---|
| Cell model and grid | `cell.blood`, `grid.blood` | `Cell`, `Color`, `Attr`, `Style`, `Border`, `GraphemePool`, `Grid`, `new_grid`, `resize`, `clear`, `push_clip`, `pop_clip`, `reset_clips`, `cell_text`, `cell_width`, `cell_style`, `cell_link` |
| Drawing and sub-cell glyphs | `draw.blood`, `subcell.blood` | `put_char`, `put_grapheme`, `put_str`, `put_str_clipped`, `put_str_fit`, `fill_rect`, `clear_rect`, `hline`, `vline`, `draw_box`, `blend_rect`, `Glyphs`, `glyphs_named`, `glyphs_for`, `put_octant`, `put_braille`, `put_eighth_h`, `put_eighth_v` |
| Diff encoder and scrolling | `encode.blood`, `scroll.blood` | `Encoder`, `new_encoder`, `encoder_inline`, `inline_area`, `encoder_follow`, `encoder_forget`, `Encoder.note_resume`, `redraw`, `diff`, `CursorShape`, `write_cursor_shape`, `write_private_mode`, `EncoderStats` |
| Persistent screen | `screen.blood` | `Screen`, `Screen.new`, `Screen.from_caps`, `Screen.stale`, `Screen.fit`, `Screen.present`, `Screen.wait_deadline`, `Screen.read_event`, `Screen.read_event_at`, `Screen.keys_from_start`, `Screen.keys_from_host`, `Host.show`, `Look`, `Pen`, `Spot`, `Drawn`, `tone_color`, `ink_pen` |
| Split-footer scrollback | `split_scrollback.blood` | `SplitScrollback`, `SplitScrollback.RowEnd`, `write_split_scroll_down`, `write_split_linefeeds_at_bottom`, `write_split_clear_line`, `write_split_clear_row`, `write_split_viewport_scroll` |
| OSC and DCS writers | `osc.blood` | `write_passthrough`, `write_title`, `write_title_osc0`, `write_link_open`, `write_link_close`, `write_cursor_color`, `write_cursor_color_reset`, `write_mouse_pointer`, `write_mouse_pointer_reset`, `write_explicit_width`, `write_notification`, `ProgressState`, `write_progress`, `ClipboardTarget`, `clipboard_sequence_size`, `write_clipboard_target`, `write_clipboard_query`, `ProgramStatus`, `write_program_status`, `ProgramResume`, `write_program_resume` |
| Capabilities and replies | `color_caps.blood`, `caps_replies.blood` | `Kind`, `Mux`, `NotifyProto`, `Support`, `ImageProtocol`, `SyncOutputMode`, `SyncFrame`, `Env`, `Caps`, `caps_for`, `caps_from_term_env`, `caps_from_env`, `caps_from_remote_env`, `caps_from_remote_env_snapshot`, `look_from_caps`, `write_caps_probe`, `write_caps_probe_extended`, `ExtendedProbeOptions`, `Caps.apply_event`, `Caps.apply_reply_raw`, `Caps.apply_decoded`, `KittyApcReply`, `parse_kitty_apc_reply`, `Host.set_palette` |
| Palette and root ground | `palette.blood` | `CapLab`, `CapPalette`, `rgb_to_ansi256_euclidean`, `Ground`, `Ground.heard`, `write_ground`, `palette_define`, `write_palette` |
| Untrusted text sanitization | `sanitize.blood` | `is_term_hazard`, `has_term_hazard`, `push_sanitized`, `sanitize`, `push_visible`, `sanitize_visible` |
| Streaming input decoder | `input.blood`, `input/escape.blood`, `input/replies.blood`, `input/stream.blood` | `Event`, `Event.types`, `Event.printable_scalar`, `Event.at_us_key`, `KeyBind`, `Event.binding`, `InputMode`, `InputForm`, `RawProtocol`, `ResetMode`, `Decoder`, `Decoder.Options`, `decoder`, `next_event`, `next_event_at`, `decoder_deadline`, `decoder_expire`, `decoder_compact`, `InputStream`, `input_stream`, `decode`, `decode_host_report`, `note_host_resize`, `compact_input`, `write_probe`, `write_kitty_keyboard` |
| Host and cross-thread wake | `host.blood`, `wake.blood`, `win_console.blood` | `Host`, `HostOptions`, `Winsize`, `Modes`, `Host.open`, `host_open_fds`, `Host.read`, `Host.read_from`, `Host.write`, `Host.apply`, `Host.size`, `Host.close`, `Host.set_inline_rows`, `Host.set_cursor_shape`, `Host.set_cursor_color`, `Host.set_progress`, `clip_seq`, `RunOptions`, `run_options`, `StepClock`, `WakeChannel`, `Waker` |

`scroll.blood` checks for scrolling inside `diff` when no `inline_area` reservation is pending,
`Encoder.hard_scroll` is enabled (disabled by `encoder_inline`), and at least 3 rows exist and
changed; it searches for a band only after screening for a row-hash-named shift or a promising
changed run, and emits a scroll only when the band's gain clears its floor and estimated savings
exceed the scroll cost, so list scrolls can move the band instead of rewriting every row. Package
working notes and mode-pairing invariants live in [`AGENTS.md`](AGENTS.md); unit and conformance
suites
live in `*_tests.blood`.

## In-memory rendering with `Screen`

`Grid` stores packed two-lane 16-byte cells (`Cell { a, b }`, shared bit constants in `ui.tokens`,
multi-codepoint clusters in `GraphemePool`) with row-level damage tracking and a scissor clip
stack. Drive `Screen` directly in memory for tests or headless output without opening a PTY:

```blood
let look = terminal.Look { theme: ui.tokens.Theme.Dark, depth: std.sys.ColorDepth.Truecolor }
let u = terminal.Screen.new(look, 20u16, 4u16)
let _ = terminal.put_str(mut u.grid, 0, 0, "hello", terminal.default_style())
let bytes = u.present(1u64)
assert bytes > 0
assert terminal.cell_text(u.grid, 0, 0) == "h"
```

Note that `cell_text`, `cell_width`, and `cell_style` carry `requires col < g.cols && row < g.rows`.
`Screen.from_caps(caps, theme, cols, rows)` keeps the full `Caps` (including GNU screen and
`force_truecolor` policy) rather than only a `Look`.

## Host loop, services, and wake

`Host` is a synchronous edge for an application-owned loop (no reactor or callbacks):

- **Required services:** `Host.open` and `host_open_fds` need `HostSys`, `std.os.Libc`,
  `std.os.ExitCleanup`, and `std.sys.Env` (used to guard startup probes inside GNU screen, omitting
  `XTGETTCAP RGB` and `Tc`). Ongoing `Host.read`, `Host.write`, `Host.show`, `Host.apply`, and
  `Host.close` need `HostSys`, `std.os.Libc`, and `std.os.ExitCleanup`.
- **Options:** `HostOptions` defaults to `mouse: true`, `kitty: true`, `probes: true`, and
  `inline: 0` (non-zero reserves an inline region of up to that many rows, capped at the current
  terminal height; `Host.inline_rows` records at least `1` row once reserved).
  `Host.set_inline_rows` only updates the teardown snapshot (and POSIX `SIGCONT` resume
  reservation), clamped to
  `[1, opts.inline]`, without writing to the terminal; `Screen` callers resize via `Screen.fit` (or
  `Event.Resize`), call `Screen.present`, and flush through `Host.show`, which updates
  `set_inline_rows` before growing and after a full-frame shrink.
- **Wait and resize:** `Host.read(deadline, mut dest)` returns on input, resize, or the nanosecond
  deadline. Both DEC mode 2048 reports (`CSI 48 ; ... t`) and host-synthesized resize reports
  (`CSI = 48 ; ... t`) decode to `Event.Resize`. Pass `u.wait_deadline(deadline)` so pending
  incomplete escapes, replies, or pastes expire on time, and call `u.keys_from_host(h)` before
  draining `u.read_event_at` / `u.read_event`.
- **Presenting and closing:** Call `h.show(mut u, bytes)` every turn, even when `bytes == 0`, so
  pending mode changes and probes flush. Always finish with `Host.close(move h)` to restore modes
  and consume the linear guard.
- **Cross-thread wake:** `HostSys` is not `shareable`. Open a `WakeChannel` on the UI thread
  (`TermWakeCtlSys`, `std.os.Libc`), hand `ch.waker()` (`Waker`, needing only the `shareable`
  `TermWakeSys`) to background workers, push work to a `std.sync.Channel` before calling
  `Waker.wake()`, and drain after `WakeChannel.wait` or `WakeChannel.wait_host` returns. When
  `wait_host` returns a positive bitmask containing `WAIT_RESIZE` (paired with `WAIT_RESUMED` on
  POSIX `SIGCONT`, and possibly combined with `WAIT_WAKE`, `WAIT_INPUT`, or `WAIT_EXTRA`), those
  resize/resume notifications have already been drained and `Host.read` will not rediscover them:
  query `h.size()`, snapshot `(u.cols, u.trows)`, and call `Screen.fit` when both dimensions are
  non-zero. This direct `Screen.fit` recipe covers rendering only: it leaves cached pixel-mouse cell
  geometry in `u.keys.form` (`InputForm`) and `Modes` untouched, so with DEC mode 1016 active and no
  in-band resize report, later pixel-mouse clicks can map to stale cells. Callers using DEC mode
  1016 pixel mouse should use the normal `Host.read` report path or the `tui` wake loop (which
  refreshes decoder geometry and `Modes` before decoding subsequent input); standalone `InputStream`
  callers refresh geometry with `note_host_resize` (and pass the returned `Event.Resize` to
  `Modes.hear` when tracking `Modes`). On a non-zero
  size whose clamped `(u.cols, u.trows)` did not change while `!u.inband` (for example, a shrink and
  grow back without a DEC mode 2048 in-band report), or whenever `WAIT_RESUMED` is set (even at an
  unchanged or zero size, or with `u.inband` set), also call `redraw(mut u.grid, mut u.enc)`, set
  `u.drawn = .None`, and call `inline_area(mut u.enc, u.rows.to_u64())` when `u.inline != 0` so the
  next `Screen.present` repaints the frame or re-reserves the inline area; call
  `u.enc.note_resume()` only when `WAIT_RESUMED` is set (it resets the tracked inline cursor row to
  `0`). Close with `WakeChannel.close(move ch)`. Unsupported targets such as Wasm return `-ENOSYS`.

## Input decoding and untrusted text

- **Layout-aware keys:** Match character shortcuts with `ev.types('q')` (or physical US positions
  with `ev.at_us_key` / `ev.binding`) and filter out `KEY_RELEASE` under the Kitty keyboard
  protocol. Use `ev.printable_scalar()` to extract a typed printable Unicode scalar on `KEY_PRESS`
  or `KEY_REPEAT` without chord modifiers (allows `MOD_SHIFT` and lock bits; rejects
  `is_term_hazard` scalars, surrogates, and Kitty functional keys `0xE000..=0xE06E`). With
  `Decoder.Options.preserve_kitty_code`, `Event.Key.code` holds the raw Kitty codepoint instead of
  associated text.
- **Capability replies:** `Screen` applies incoming probe replies automatically. Standalone
  `Decoder` / `InputStream` callers should prefer `Caps.apply_decoded` (before compacting the input
  buffer) for framed-reply coverage (XTVERSION, DECRPM, XTGETTCAP, OSC 99/1337/7501, DA1/Sixel,
  XTSMGRAPHICS, Kitty keyboard flags, CPR, and Kitty graphics APC; see also
  `parse_kitty_apc_reply`); raise `Decoder.Options.max_string_bytes` above the 128-byte default (for
  example to `4096`, since overflowed frames are rejected) and set `InputForm.expect_cpr = true`
  while awaiting a CPR so non-private `CSI row ; col R` is marked as a CPR instead of being treated
  as a key or rejected. `Caps.apply_event` handles only the decoded-event subset (XTVERSION,
  DECRPM, KittyFlags, Truecolor, and DA1, without raw build strings, raw OSC/APC replies, or DA1
  Sixel parameters), while `Caps.apply_reply_raw` expects one complete, already framed and
  caller-gated `ESC`-prefixed reply.
- **Sanitizing untrusted text:** Check `has_term_hazard(s)` on hot paths to stay borrowed. Use
  `sanitize` (keeps newlines) or `push_sanitized(mut out, s, allow_newlines)` to strip complete
  CSI/OSC/DCS/SOS/PM/APC and two-byte ESC sequences, drop CR and other `is_term_hazard` scalars
  (C0, DEL, C1, line/paragraph separators, BiDi controls), turn tabs into spaces, and replace
  invalid UTF-8 bytes with `U+FFFD`. Use `sanitize_visible` / `push_visible` when controls and
  invalid bytes should remain readable as escapes (`\n`, `\t`, `\r`, `\e`, `\xNN`, `\u{NNNN}`).

## Environment variables

`caps_from_env()` and `caps_from_remote_env()` read `std.sys.Env`; `caps_from_term_env(env)` and
`caps_for(...)` are pure. Under SSH or mosh (`SSH_CONNECTION`, `SSH_CLIENT`, `SSH_TTY`,
`MOSH_CONNECTION`), `caps_from_env()` sets `remote = true` to isolate inherited local emulator
identity while keeping explicit overrides; `caps_from_remote_env()` (and
`caps_from_remote_env_snapshot`) additionally drops `BLOOD_TERM_GLYPHS` and `ZELLIJ*`.

| Variable | Effect |
|---|---|
| `TERM`, `COLORTERM` | Base color depth and terminal hints, matched after trimming ASCII whitespace and ignoring ASCII case (`dumb` selects `Mono` unless `FORCE_COLOR` or `CLICOLOR_FORCE` overrides it; GNU screen selects `C256` unless forced; else `COLORTERM` `truecolor`/`24bit`, `TERM` ending in `-direct`, `TERM` in `xterm-ghostty`/`xterm-kitty`/`wezterm`/`alacritty`, or local `WT_SESSION` selects `Truecolor`; `256color` selects `C256`; otherwise `C16`) |
| `NO_COLOR` | Non-empty selects `std.sys.ColorDepth.Mono` (empty does not disable color) |
| `FORCE_COLOR`, `CLICOLOR_FORCE` | When non-empty and not `0`, sets `Env.force_color` (via `std.sys.ColorMode.env_override()`) so `TERM=dumb` falls through to normal color-depth resolution while keeping `Glyphs.Ascii` unless `BLOOD_TERM_GLYPHS` sets a valid override; still yields to non-empty `NO_COLOR` (where `env_override()` returns `.Never`, leaving `Env.force_color` `false`), and `0` does not disable color on non-`dumb` terminals |
| `BLOOD_TERM_TRUECOLOR`, `OPENTUI_FORCE_TRUECOLOR` | When set to `1` or case-insensitive `true` (not `0`), forces `Truecolor` (including inside GNU screen, where `in_screen` otherwise selects `C256`), still yielding to `NO_COLOR` (and `TERM=dumb` unless `FORCE_COLOR` or `CLICOLOR_FORCE` overrides it) |
| `BLOOD_TERM_GLYPHS` | Overrides `Glyphs` (`octant`, `block`, or `ascii`, case-insensitive); otherwise `Ascii` for `TERM=dumb`, `Octant` for Ghostty, libghostty, Kitty, and WezTerm, else `Block` |
| `BLOOD_TERM_{NOZWJ,UNICODE,WCWIDTH}`, `OPENTUI_FORCE_{NOZWJ,UNICODE,WCWIDTH}` | Presence forces `ui.tokens.WidthMethod` (checked in order: `NoZwj`, `Unicode`, `Wcwidth`) |
| `FORCE_HYPERLINK`, `OPENTUI_FORCE_EXPLICIT_WIDTH` | Overrides OSC 8 hyperlink and explicit-width support |
| `OPENTUI_GRAPHICS`, `OPENTUI_IMAGE_PROTOCOL` | Controls graphics disablement and `ImageProtocol` (`auto`, `kitty`, `sixel`, `blocks`) |
| `OPENTUI_NOTIFICATIONS`, `OPENTUI_NOTIFICATION_PROTOCOL` | Overrides desktop notification support and `NotifyProto` |
| `TMUX`, `STY`, `ZELLIJ`, `ZELLIJ_SESSION_NAME`, `ZELLIJ_PANE_ID` | Multiplexer detection (`Mux`); `TMUX` and `STY` must be non-empty (empty values are ignored); when `remote = true`, `TMUX` and `ZELLIJ*` do not select `Mux.Tmux` or `Mux.Zellij`, though retained `TMUX` (and `ZELLIJ*` in `caps_from_env`) still keeps `TERM=screen*` from being classified as GNU screen when `STY` is unset or empty, and non-empty `STY` still selects `Mux.Screen` |
| `TERM_PROGRAM`, `TERM_PROGRAM_VERSION`, `TERM_FEATURES`, `WT_SESSION`, `VHS_RECORD`, `VTE_VERSION`, `XTERM_VERSION`, `KONSOLE_VERSION`, `TERMUX_VERSION`, `ALACRITTY_SOCKET`, `ALACRITTY_LOG` | Local emulator identity and version hints (ignored when `remote = true`) |
| `BLOOD_TERM_CLOCK` | Read by `run_options()`; `step` enables `RunOptions.step_clock` |

## Check & test

```sh
blood check pkg/terminal/
blood test pkg/terminal/
```
