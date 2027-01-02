# xml

A bounded, incremental XML 1.0 token scanner with qualified-name attributes, entity decoding and
escaping. Pure Blood (`caps: []`), no FFI, no I/O, and no external entity loading.

```blood
let s = xml.Scanner.new()
s.push(part)
s.finish()
loop {
    match s.next()? {
        .Token { token } => {
            if token.kind is .StartTag && token.named(s.buffer(), "sheet") {
                if token.attr(s.buffer(), "name") is .Some(attr) {
                    let name = attr.value(s.buffer())
                    let _ = name
                }
            }
        },
        .NeedMore | .Eof => break,
    }
}
```

## Scanning chunks

- `Scanner.new()` uses `Options.standard()`: at most 16 MiB per pending token, 65,536 attributes
  per tag, `max_buffer_bytes = 0` (effective `2 * max_token_bytes`, saturating at
  `std.u64.MAX`, i.e. 32 MiB by default), and `reject_duplicate_attrs = true`.
  `Scanner.with_options(opts)` overrides any of these fields.
- `push(chunk)` appends bytes and compacts already-consumed bytes without checking
  `max_buffer_bytes` (for callers that already bound chunk sizes, such as streaming protocol frontends). `try_push(chunk)` enforces the effective `max_buffer_bytes` cap on unread
  bytes plus `chunk.len` before compacting or allocating, failing `Error.TooLarge` without
  mutating the buffer or poisoning the scanner so callers can drain `next()` or retry a smaller
  slice. `finish()` marks physical end of input. Call `next()` until `NeedMore`, feed another
  chunk (or `finish()`), then drain again. Every successful `push` or `try_push` invalidates
  earlier token offsets.
- `Step` is `.Token { token }`, `.NeedMore` (feed more or call `finish()`), or `.Eof` after
  `finish()` at a token boundary. `offset()` is the absolute byte offset of the next unconsumed
  byte; `buffered_bytes()` is the unread carry size; `buffer()` is the slice token spans index.
- Scanning resumes from carried incremental state across `push` calls, so fragmented long text,
  tags, attributes, comments, CDATA, PIs and declarations only examine new bytes (plus a constant
  delimiter overlap) instead of rescanning the pending token. `examined_bytes()` reports that
  deterministic scanning-work counter; tokens still return on their closing or delimiter byte
  before `finish()`.
- `Token` carries stable byte spans and `TokenKind`: `Text`, `StartTag`, `EndTag`,
  `EmptyTag`, `Comment`, `Cdata`, `Pi`, `Declaration`. `content()` slices the inner payload:
  raw text, comment or CDATA body, PI data after its target, declaration bytes after `<!`, or
  tag bytes after the qualified name.
- Comments, CDATA, PIs, declarations (`DOCTYPE` and friends) and text are tokens; CDATA content is
  literal and not entity-decoded. A `>` inside a quoted attribute value stays in the value.
  Scanned tokens validate UTF-8 and XML 1.0 `Char` scalars (refusing NUL, disallowed C0 controls,
  surrogates, overlongs and `U+FFFE`/`U+FFFF`) as well as XML 1.0 `NameStartChar` / `NameChar`
  names; `--` inside a comment, literal `]]>` inside text, missing whitespace between attributes,
  a duplicate qualified attribute (unless `reject_duplicate_attrs` is `false`), a stray `]` at
  declaration bracket depth 0, a reserved `xml` PI target in any ASCII case (except lowercase
  `<?xml` followed by XML whitespace at offset 0 or right after a leading UTF-8 BOM), a missing
  quote or equals, or a malformed name fails closed across arbitrary chunk splits.

## Names and attributes

Qualified names are preserved in full. `Token.qualified(buf)` returns `prefix:local`,
`prefix(buf)` the part before the last colon (empty when unprefixed), and `local(buf)` the part
after it. `named(buf, name)` and `attr(buf, local_name)` match the local name. Iterate a tag's
attributes in document order with `Token.attrs(buf)` and `Attributes.next(buf)` to see each
`Attribute`; `attr_qualified(buf, "r:id")` matches the exact qualified name. Each attribute keeps
its original quote byte and exposes `qualified`, `prefix`, `local`, `raw_value` and decoded
`value`. Attribute spans live in the same buffer as their token.

## Entities and escaping

- `decode(src)` and `decode_into(src, mut out)` decode the five predefined XML entities
  (`amp`, `lt`, `gt`, `quot`, `apos`) and valid decimal or lowercase-hex (`&#x...`, per XML 1.0
  `[66]`; uppercase `&#X...` stays verbatim) numeric references. Unknown names, malformed
  references and invalid XML scalars (zero, controls outside tab/LF/CR, surrogates, past
  U+10FFFF) stay verbatim. No DTD or external entity is ever loaded; a `<!DOCTYPE>` token is
  returned as scanned bytes and `&xxe;` stays literal. `decode` returns UTF-8 text, replacing
  ill-formed bytes deterministically with U+FFFD; `decode_into` preserves raw bytes.
- `escape_text(mut out, s)` escapes `& < >` and CR as numeric entities, keeps quotes literal,
  and drops invalid XML 1.0 control bytes as well as `U+FFFE` and `U+FFFF` so escaped output
  round-trips through `Scanner`. `escape_attr(mut out, s)` also escapes `" '`, tab and LF. Both
  leave other valid UTF-8 unchanged.

## Errors and limits

`Error` has `Malformed { at, fault }`, `Truncated { at }`, `TooLarge { at, cap }`,
`TooManyAttributes { at, cap }` and `WrongState { at }`. Offsets are absolute byte offsets in
the fed stream. A malformed or truncated construct fails the same way regardless of chunk splits:
`Truncated` points at the start of an unfinished token when `finish()` arrives first; a pending
token over `max_token_bytes` fails `TooLarge` before growing without bound. The first scan error
poisons the scanner, so later calls answer `WrongState` instead of resynchronising; pushing after
`finish()` is refused the same way (while `try_push` rejects
`TooLarge` before touching the buffer or poisoning the scanner).

The scanner does not build a tree, match start and end tags, resolve namespace bindings, validate
a single root, interpret DTD/entity declarations, perform XML 1.0 §2.11 CRLF line-ending
normalization or §3.3.3 attribute-value whitespace normalization, or strip a leading UTF-8 BOM
(which is emitted as a `Text` token). Those are consumer decisions. With `try_push`, unread bytes
stay bounded by `max_buffer_bytes`; with `push`, the caller controls chunk size so the carry holds
at most one chunk plus one pending token bounded by `max_token_bytes`.

## Writing XML

`Writer` emits bounded, strictly validated XML 1.0 into an owned `Vec<u8>`. Every failing write
rolls back its partial bytes and leaves the open-element stack unchanged, except that `finish()` and
`finish_bytes()` consume the writer, and `element()` skips rollback if its body calls `clear()` or
replaces/swaps the writer (failing with `Writer.Error.UnexpectedState` on normal return, or
propagating the body's error on failure).

```blood
let w = xml.Writer.new(xml.Writer.Options { indent: .Spaces(2) })
w.declaration()?
w.element("root", { mut w =>
    w.attr("version", "1")?
    w.text_element("key", "a & b")?
    w.empty_element("flag")?
})?
let doc = w.finish()?
```

- `Writer.Options` configures `indent: Writer.Indent` (`Compact`, `Spaces(u8)` where `Spaces(0)`
  matches `Compact`, or `Tab`), `empty_element: Writer.EmptyElement` (`SelfClose` vs `Expand`),
  `root: Writer.RootMode` (`Document` enforces exactly one root element; `Fragment` allows zero or
  more top-level nodes including text and CDATA), `max_depth` (default `128`), and `max_bytes`
  (default 64 MiB). `Writer.with_capacity` clamps its reservation to `max_bytes`.
- Unlike `escape_text` and `escape_attr` (which drop invalid scalars), `Writer` rejects invalid
  UTF-8, disallowed C0 controls, and `U+FFFE`/`U+FFFF` with `Writer.Error.InvalidChar` across
  `text`, `attr`, `cdata`, `comment`, and `pi` (and writes raw `\r` verbatim in `cdata`, `comment`,
  and `pi`, unlike `text` and `attr`). It also validates XML 1.0 names (rejecting invalid UTF-8 in
  names with `InvalidName`), rejects duplicate qualified attributes per start tag
  (`DuplicateAttr`), and rejects `--`/trailing `-` in comments, `]]>` in CDATA, and ASCII
  case-insensitive `xml` targets or `?>` in PIs.
- `text_element` stays inline, and elements stay inline (including nested descendants) once `text`
  or `cdata` has been written; a child element written *before* text in the same parent still gets
  indented because `Writer` is single-pass. `finish()` returns an owned `str` without copying;
  `finish_bytes()` returns `Vec<u8>`. `clear()` resets the writer while retaining capacity.

Run `blood test pkg/xml/xml_tests.blood` for the focused suite, including real OOXML parts,
qualified names, quoted `>`, comments, CDATA, numeric entities, escaping, chunk splits,
truncation prefixes and bounds.
