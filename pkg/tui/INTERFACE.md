# `pkg/tui` - Package Interface (`tui`, `tui.kit`)

`pkg/tui` exposes two public namespaces: `tui` (core types, `NodeKind`, `View`, `Runtime`, input, `VList`, commands, canvas helpers, test harness) and `tui.kit` (themed reusable widgets). The slab, layout, focus, and rasterizer files under `engine/` are `priv` internals inside `namespace tui`, reached through `Runtime` query helpers such as `node_kind`.

## Package contract
- `package.blood`: `caps: [.Env]`, `test_caps: [.Clock, .Scheduler]`.
- `deps`: `terminal` (`caps: [.Env]`, `allow_ffi: true`), `ui.tokens`, `ui.doc`, `fuzzy`.
- `ffi: Ffi {}` — no C symbols of its own; host and pipe integration tests wire `pkg/terminal` and `std.os` layers.
- Strictly free of `pkg/ui`, `unsafe`, `@intrinsic("rt_`, and floating-point layout coordinates. Layout is whole-cell integer.

## Closure Rule
1. Every container builder accepting a closure is `@inline`, takes `body: (mut View<Msg>) -> ()`, and closes its token with `defer` so early returns cannot leak open scopes. `paint_with_canvas` and `render_with_canvas` take `draw: (mut View<Msg>) -> ()` and `after_paint: (PaintPass, mut terminal.Grid) -> ()` directly.
2. Reusable container widgets (`panel`, `card`, `modal`, `table_row`) call `let g = v.open_*(...); defer v.end(move g); ...; body(mut v)` directly, without forwarding or wrapping `body` in another inline closure.

## Zero-Alloc Text & Theme Rule
- `Decl.text` is a single pre-allocated `str`, cleared via `.clear()` each frame. Measure it with `ui.tokens.str_width_range_with`, `ui.tokens.wrap_break_with`, and `ui.tokens.trim_with` directly on `Decl.text` without cloning. Use `View.text_with_suffix` for contiguous label + suffix text.
- Per-call layout and styling structs (`Style` 16 B, `Box` <= 40 B, `Scroll` <= 48 B, `Overlay` <= 48 B, leaf `*Options` <= 64 B) are flat `Copy` value types with full domain field names (`width`, `height`, `foreground`, `background`, `hover_background`, `padding`, `border_color`, `placeholder_color`, `track_color`), passed inline via labeled tail arguments or struct spread (`.{ gap: 2, ..base }`), with no interning table.
- `Theme` (> 64 B) is intentionally non-`Copy` and passed by borrow; all its fields are `Copy`, so `.clone()` allocates zero heap memory.

## Key invariants
- `Group`, `RichGroup`, and `IdScope` are `linear` structs; tokens cannot be duplicated and scopes close in LIFO order.
- Unkeyed `box`/`row`/`col` containers with `focusable: true` or a non-default `hover_background` receive a per-scope ordinal auto-`Id` (keyed by a private `AutoKey` struct, a distinct domain from user `K: std.Hash` key types via `ui.tokens.Id.child`; 64-bit hash, not collision-free) while staying transparent to descendant `ui.tokens.Id` scopes; plain unkeyed containers keep `.None` and stay out of `hover_chain`. Use `*_keyed` (or `v.keyed`) for conditional or dynamic interactive containers because earlier toggles in the same scope shift later ordinals.
- Leaf builders return `()`; read emitted node identity from `v.last_id()` or `v.child_id(key)`.

## Module map (`namespace tui`)
Run `blood map pkg/tui` for the full symbol map and `blood show <symbol>` for a signature.

- `package.blood` — deps, caps, `ffi`, batches.
- `color.blood` - `to_term_style` over `ui.tokens.PackedColor` (hierarchical node identity is `ui.tokens.Id`, with `Option<ui.tokens.Id>` for absence).
- `style.blood`, `theme.blood` — typed sizing (`Sizing`, `Align`, `Justify`, `Anchor`, `Axis`, `Border`, `Insets`), `Style`/`Box`/`Scroll`/`Overlay`, leaf `*Options`, `InkPen`, and pre-resolved non-`Copy` `Theme`.
- `view.blood` - `View<Msg>` builder; linear `Group`/`RichGroup`/`IdScope`; transparent unkeyed `box`/`row`/`col` and explicit `box_keyed`/`row_keyed`/`col_keyed`, `scroll`, `overlay`, `rich`, `push_key`/`pop_scope`, `keyed` (all keyed builders accept `K: std.Hash`), `with_theme`, plus matching `open_*`/`open_*_keyed` and `end`/`end_rich` closers.
- `leaves.blood` - `()`-returning leaves with trailing defaulted options: `text`, `text_with_suffix`, `text_untrusted`, `span`, `span_untrusted`, `link_span`, `link_span_untrusted`, `spacer`, `divider`, `button`, `badge`, `progress`, `canvas`, `input_box`, `input_span`; handlers `on_click`, `on_hover`, `on_backdrop_click`.
- `canvas.blood` - custom canvas painting types (`Canvas`, `PaintLayer`, `PaintPass` with
  `rect` and `inner_rect`).
- `commands.blood` — `CommandSpec`, `ui.tokens.KeyChord` matching (`chord`, `matches_chord`), and fuzzy command filtering.
- `vlist.blood` — `VList` (exact `i64`-row Fenwick tree), `Seek`, `VisibleRange`.
- `runtime.blood`, `engine/{host,settle}.blood` (all declare `namespace tui`) - `Action`, `Hit`, `NodeKind`, `RunConfig`, `Runtime<Msg>` (incl. `hit_at`, `click_in`, `node_kind`), `open_host`, and `run` (host I/O, flush state machine, rx decode, resize/ground probes, focus/hover settlement, render loop, canvas layering, event routing, and retained-frame queries).
- `input.blood` — `KeyEvent`, `InputAction`, `EditKind`, `InputEdit`, `TextInputState` over `ui.doc.Document`, `TextInputOptions`, `text_input`, `text_input_themed`.
- `harness.blood` — `TestApp<Msg>`, `LayoutIssue`, `AuditIssue`, `golden_diff`, `Runtime.lint_layout`, `Runtime.audit_frame`, `audit_focus`.

## Reusable widgets (`namespace tui.kit`)
- `kit/chrome.blood` — `KeyHint`, `TabItem`, `emit_title`, `resolve_panel_box`, `resolve_card_box`, `panel`, `card`, `status_bar`, `key_hints`, `tabs`. `panel` and `card` take defaulted `layout = .{}` options matching `View.*`.
- `kit/dialog.blood` — `ConfirmOptions`, `resolve_modal_overlay`, `modal` (takes `tui.Overlay` via defaulted `options`), `confirm_dialog`.
- `kit/feedback.blood` — `ToastKind`, `SpinnerStyle`, `spinner_glyph`, `toast`.
- `kit/table.blood` — `TableCol`, `TableSort`, `TableState`, width resolution helpers, `table_header`, `table_row`, `table_cell`.

## Engine internals (`priv` in `namespace tui`)
All items in the 13 engine files below are `priv` inside `namespace tui` (with cross-file helpers exposed as free `priv fn`s: `decl_*`, `laid_*`, `focus_*`, `style_*`, `paint_scratch_*`); `Runtime.laid`, `Runtime.focus`, and `View.decl` are `priv`, and `NodeKind` is promoted to `pub enum tui.NodeKind` in `runtime.blood`.
- `engine/packed.blood`, `engine/slab.blood` - 16-byte `TuiStyle` and packed enums; SoA `Decl` (`aux_color`, `slot`, `pad_sides`), `Laid`, `RichSpan`, `NodeHit`, slot tables.
- `engine/{metrics,measure,flex,place,hit}.blood` - `layout(decl, cols, rows, mut laid)` and `hit_test(decl, laid, col, row) -> Option<NodeHit>`.
- `engine/{scratch,text,widgets,raster,surface}.blood` - rasterizer (`PaintScratch`, `paint*`,
  `paint_overlays*`); public canvas pass types live in `canvas.blood`.
- `engine/focus.blood` - `FocusState`, focus traversal, collapsed-focus sync, overlay focus traps (`active_trap*`).
