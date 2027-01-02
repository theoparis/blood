# jsonschema.gen

Pure-Blood, zero-`unsafe` deterministic JSON Schema to Blood type generator
(`namespace jsonschema.gen`, `caps: []`, no FFI, no I/O). Depends only on
[`pkg/jsonschema`](../README.md) and [`pkg/graph`](../../graph/README.md)
(plus `std.json` for RFC 6901 pointers).

## What it emits

- **Objects:** `@derive(std.Json, std.Eq, std.Show)` structs (adding `Copy` when
  non-empty, every field is `Copy`, and conservatively `<= 64` bytes). Optional
  fields emit `Option<T> = .None` with `@std.Json(omit_empty: true)`;
  required-but-nullable fields emit `Option<T>` without `omit_empty` so `null`
  stays on the wire. Objects with an empty `""` property key or explicit
  `additionalProperties` (`true` or a schema) alongside `properties` fall back
  to `std.json.Value` so extra keys are never silently dropped.
- **String enums:** `@derive(Copy, std.Json, std.Eq, std.Show)` enums plus a
  `pub fn <Name>.as_str(v: <Name>) -> str` helper returning the exact wire
  string (`None` / `Some` variants are suffixed with `_`). Unions of
  single-string `enum` / `const` branches collapse into one enum; enums
  containing `""` fall back to `str`, and `enum: []` falls back to
  `std.json.Value` (not `null`).
- **Tagged unions:** non-recursive `oneOf` / `anyOf` object unions with a shared
  required single-literal string property (or explicit `discriminator.propertyName`
  and `discriminator.mapping`) emit `@std.Json(tag: "<prop>")` enums, omitting
  the tag field from each variant.
- **Maps:** `additionalProperties` objects without fixed `properties` emit
  `std.BTreeMap<str, T>` (comparison-based, no unseeded hash maps on untrusted
  keys).
- **Arrays and newtypes:** non-recursive named array aliases within
  `min(max_depth, 127) - 1` (total generic nesting capped at 127 wrappers) inline directly as `Vec<T>`. Named scalars and fallback
  types emit `@std.Json(transparent: true)` single-field `pub raw: T` newtypes
  (with `Copy` on `Copy` scalars). Direct value-size recursion, recursive tagged
  unions, conflicting `allOf`s (including conflicting `additionalProperties`),
  sibling schema keywords on `$ref` (Draft 2020-12) or `oneOf`/`anyOf`, and
  untagged unions fall back to `std.json.Value`.
- **Bounds and validation:** `target_namespace` is validated as dot-separated
  non-keyword ASCII identifiers (`<= 128` bytes per segment, `<= 1024` bytes total). Identifiers are clamped
  to `<= 128` bytes with amortized O(log n) collision suffixes. Local `$ref`s,
  planned type expressions, and `Copy` sizes are memoized per node so diamond
  `$ref`s stay linear, bounded by `max_depth`, `max_nodes`, `max_ref_hops`, and
  `max_steps`. `RefRoot` selects `#/$defs` or `#/components/schemas`.

## API

`generate`, `Options`, `RefRoot`, `Error`, and `Error.Kind`.
