# bibtex

Pure-Blood BibTeX database reader with structured entries and typed errors
(`caps: []`, no FFI, no dependencies).

## API

```blood
let entries = bibtex.parse(src)?
let entry = entries[0]
let key = entry.key
let kind = entry.kind          // ASCII-lowercased, e.g. "book"
let fields = entry.fields      // Vec<bibtex.Field>, source order
let title = entry.get("title") // Option<view str>; pass the lowercase field name
```

`Entry.get(name)` expects an ASCII-lowercased field name: `entry.get("title")` works,
while `entry.get("Title")` returns `None`. It borrows the first matching field value
from `entry` (`from { entry }`) instead of cloning.

- `bibtex.parse(src: str) -> Vec<bibtex.Entry> fails { bibtex.Error }` parses
  entries in source order. Supported syntax: `@book`, `@article`, and arbitrary
  entry types; `{` or `(` entry delimiters; braced, quoted, and bare values;
  `#` concatenation of value parts; `%` line comments; and
  `@comment`/`@string`/`@preamble` blocks.
- `bibtex.Entry { key, kind, fields }` and `bibtex.Field { name, value }` keep
  raw BibTeX text. Field names and entry kinds are ASCII-lowercased; keys and
  values retain source bytes. Duplicate fields are preserved in `fields`;
  `Entry.get(name)` expects a lowercase name and returns the first match as a
  borrowed view.
- Entry types, field names, and bare tokens accept ASCII letters, digits, `_`,
  `-`, `+`, `:`, `.`, and `/` (so biblatex-style names such as `author+an`
  work); delimiters such as `{`, `}`, `(`, `)`, `,`, `=`, `"`, `#`, `%`, and
  whitespace terminate or reject them, and `%` starts a comment.
- Citation keys keep all source bytes and stop at ASCII control bytes
  (`0x00..=0x1F`, `0x7F`), ASCII space, or `{}(),="#%`, so keys such as
  `O'Brien`, `müller`, `k&b`, and `a+b:c.d/e` parse.
- Value rules:
  - A single-part braced or quoted value is returned between its outer
    delimiters, untouched (inner braces, escapes, whitespace, and `%` included);
    a single bare token is returned as-is.
  - `#` concatenations are accepted and returned as the raw source span from
    the first part's first byte through the last part's last byte, including
    delimiters, `#`, and whitespace or comments between parts.
  - Braced values balance `{}` by raw brace depth with no backslash escape, so
    `{foo\}` ends at the first `}`. Inside quoted values, `{...}` groups also
    balance by pure brace depth with no backslash escape (quotes inside braces
    are literal); at depth 0 only `\"` and `\\` are skipped as escapes.
  - `@comment` skips a balanced `{...}`/`(...)` body only after spaces or tabs,
    otherwise it skips to end of line (or EOF); `@string` and `@preamble`
    require `{` or `(`, and their bodies skip `%` comments and quoted/braced
    values with the same scanners.
- `bibtex.Error { kind: bibtex.Error.Kind, at: u64 }` carries a companion
  `bibtex.Error.Kind` and a zero-based byte offset `at`: `MissingEntryType`,
  `MissingEntryBody`, `UnclosedGroup`, `EmptyKey`, `MissingFieldName`,
  `MissingEquals`, `MissingValue`, `UnterminatedValue`, `EmptyValue`, and
  `UnexpectedEnd`.

## Limitations

The reader is intentionally a raw syntax layer: it does not expand `@string`
macros (including inside `#` concatenations), decode LaTeX accents/commands,
parse BibTeX names, sort entries, or render citations. Those normalizations
stay with callers.

## Tests

```sh
blood check pkg/bibtex/
blood test pkg/bibtex/
```