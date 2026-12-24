# xz

Pure-Blood, zero-`unsafe` XZ/LZMA2 codec with no capabilities (`caps: []`) and no FFI.
One-shot calls take a complete buffer; incremental decoders/encoders accept arbitrary fragments
with working state bounded by configured limits. Inspection returns index records without payloads.

Query live signatures and docs:

```sh
blood map pkg/xz/xz --docs
blood show --docs xz.StreamDecoder xz.Options xz.EncodeOptions
```

## XZ decoding

```blood
let out: Vec<u8> = xz.decompress(input, 8_388_608u64)?
let opts: xz.Options = xz.Options { max_out: 16_777_216u64 }
let kept: Vec<u8> = Vec.new<u8>()
let n: u64 = xz.decompress_into(input, opts, mut kept)?
let decoded: xz.Decoded = xz.decompress_consumed(input, 8_388_608u64)?
```

`decompress`/`decompress_with`/`decompress_into` decode concatenated or multi-block XZ streams
with four-byte-aligned zero padding and None/CRC32/CRC64/SHA-256 checks; `decompress_into`
appends and restores `out` on error. `*_consumed` variants return `Decoded`/`DecodedInto`
(`bytes`/`written`, `consumed`, `unsupported_check`) and warn instead of failing on the
first unsupported check.

`Options` defaults (hard caps): `max_out` 64 MiB of new bytes per call (0 admits only empty
output), `max_dict` 64 MiB, `max_blocks` 65,536, `max_memusage` `u64.MAX` (per-block memory:
base + LZMA2 fixed/dictionary + Delta/BCJ overhead), `single_stream` false, `ignore_check`
false. `ignore_check` skips only payload check verification; framing/header/block/index/footer
checks still apply. Unknown check IDs fail `UnsupportedCheck` unless handled as above.

`decode_block(input, block: BlockInfo, options: Options)` decodes one block using
`inspect`/`inspect_block` metadata from complete archive bytes; it validates that block's
header, chain, declared/index sizes, padding, check, dictionary cap, and exact size, but not
other blocks or the stream index/footer. Refusals use named `Error` variants.

`inspect`/`inspect_block` parse and validate headers, indexes, footers, padding, checks, and
block filter metadata without decoding payload bytes or verifying payload checks; use
`decode_block` for payload. `inspect` has no memory limit; `inspect_with_limit(input, memlimit)`
bounds liblzma-style backward index-memory accounting and checks record count before
materializing records, not total RSS or caller-owned input, and returned vectors have their
own allocation cost. `InspectError.MemoryLimit(required)` is exhaustive;
`check_name`/`check_size_bytes` report check metadata.

## Streaming XZ decoding

```blood
let d: xz.StreamDecoder = xz.StreamDecoder.new(xz.Options.default())
let out: Vec<u8> = Vec.new<u8>()
let n: u64 = xz.StreamDecoder.push(mut d, chunk, mut out)?
let tail: u64 = xz.StreamDecoder.finish(mut d, mut out)?
let consumed: u64 = xz.StreamDecoder.consumed(d)
let done: bool = xz.StreamDecoder.finished(d)
```

`StreamDecoder.new(options)` is strict: unsupported check IDs fail `UnsupportedCheck` unless
`options.ignore_check` skips payload verification. `with_warnings(options)` accepts them
unverified and counts one warning per stream header (`unsupported_warnings(d)` returns
`{ count, first_id }`); `ignore_check` suppresses warnings (zero/`None`).

`push`/`finish` append decoded bytes and return the count; both are transactional per call
(rollback only bytes added, mark failed, later calls fail). `finish` validates end of stream,
padding, and truncation; `single_stream` stops after the first stream. `push_partial`/`finish_partial` keep emitted output before errors; `finish_partial` also
decodes complete symbols from an EOF-truncated compressed chunk before `Truncated`/`Corrupt`
(bounded by `max_out` and declared block size). Repeated finish returns 0; `SM_DONE`
single-stream calls are no-ops until explicit finish, then push/partial fail `Malformed`; a
failed decoder fails `Corrupt`.

Direct-sink `push_sink<E>`/`finish_sink<E>` take `from {}` callbacks with owning self-contained
error `E` and return `Result<u64, SinkFailure<E>>` (`.Decode { error, accepted }` or
`.Sink { error, accepted }`). Output slices are valid only during the callback; copy/consume
them immediately. `accepted` counts prior `Output` bytes accepted by `Ok(())`; rejecting a
slice/event excludes it, stops callbacks, marks failed, and returns `SinkFailure.Sink`.
Decoder errors return `SinkFailure.Decode` with accepted prefix; later calls are terminal and
never call the sink. `finish_sink` mirrors `finish_partial` at EOF, but never parses headers
or emits `Warning`; rejection during its complete-symbol prefix takes precedence over
corrupt/truncated errors, and repeated `finish_sink` returns `Ok(0)` without callbacks.

`push_sink_events<E>` takes `dispatch: |SinkEvent| -> Result<(), E> from {}` receiving
`.Output { data }` and synchronous `.Warning { id, consumed_bytes, decoded_bytes }`. A `Warning`
is delivered when a stream header with an unsupported check ID is parsed under `with_warnings`
and not `ignore_check`, before any output decoded after it; counters are exact consumed-input
and total-decoded values at that boundary. Warning count/first id increment before dispatch,
even on rejection. Rejecting either event excludes it from `accepted`, stops callbacks, marks
failed, and returns `SinkFailure.Sink` (0 for first warning rejection, or prior accepted output
bytes for later warning rejection); later calls return `SinkFailure.Decode { error: Corrupt,
accepted: 0 }` with zero callbacks. `push_sink` forwards `.Output` and ignores `.Warning`.
Package tests pin rejection counters and terminality.

With a single-stream XZ input whose header declares unsupported check ID 5, this returns owned
output bytes and the first warning id:

```blood
priv enum SinkFault { Reject }

priv fn decode_events(unknown_xz: [u8]) -> Result<(Vec<u8>, u8), xz.SinkFailure<SinkFault>> {
    let dec: xz.StreamDecoder = xz.StreamDecoder.with_warnings(xz.Options.default())
    let out: Vec<u8> = Vec.new<u8>()
    let id: u8 = 0u8
    let _: u64 = xz.StreamDecoder.push_sink_events<SinkFault>(mut dec, unknown_xz) { event =>
        match event {
            .Output { data } => out.push_bytes(data),
            .Warning { id: wid, .. } => {
                if id == 0u8 { id = wid }
            },
        }
        .Ok { value: () }
    }?
    let _: u64 = xz.StreamDecoder.finish_sink<SinkFault>(mut dec) { data =>
        out.push_bytes(data)
        .Ok { value: () }
    }?
    .Ok { value: (out, id) }
}
```

`Options` limits are lifetime limits for a decoder: `max_out` caps total decoded bytes,
`max_dict` caps the LZMA2 dictionary, `max_blocks` caps blocks across streams, and
`single_stream` stops after the first stream. `consumed(d)` reports input bytes consumed
monotonically (never decreasing across calls) and `finished(d)` reports completion;
`consumed(d)` counts committed framing and successfully decoded compressed payload, not
buffered read-ahead. Strict push/finish rollback and strict finish on a nondeferred truncated
compressed chunk count only committed framing. Partial/sink routes (including EOF partial-chunk
finish and corruption tail release) commit compressed bytes actually advanced by the range
coder (clean 1..4-byte payload prefixes consume available bytes; an invalid first range byte
consumes none); pending lookahead bytes are excluded and counted only when range normalization
consumes them on resolution. Input progress is independent of output acceptance: when a sink
rejects a slice, `accepted` excludes it but committed input progress (including fallback/EOF
decode progress producing that slice) remains counted. Stored-chunk compressed-size overrun
recovery consumes only bytes through the declared block compressed-size boundary; later bytes
are never read. For standalone block decoding use `decode_block`.

### Native XZ Utils 5.8.4 differences and bounds

- Trailing-data timing is entry-point specific with one header parser: strict `push` rejects
  non-magic/mismatching magic immediately (`TrailingData`, rollback); `push_partial`/`push_sink`
  and finish counterparts buffer a candidate next header up to 12 bytes to match xz 5.8.4:
  complete invalid header `Corrupt`, incomplete non-matching prefix at EOF `TrailingData`,
  incomplete matching magic prefix `Truncated`; `single_stream` ignores trailing bytes.
- Corrupt compressed-chunk fallback is route-specific. Strict `push` never peeks or defers: a
  malformed complete compressed chunk fails immediately (`Corrupt`/`SizeMismatch`) with
  rollback, and a mixed strict call on a deferred decoder fails immediately. Partial/sink
  routes roll back the failed fast attempt and, when a chunk payload ends exactly at a fragment
  boundary while declared block compressed size still permits another byte, retain bounded
  payload/state until the next nonempty push supplies a real lookahead byte or finish resolves
  EOF with no byte. Empty pushes do not resolve the wait; the lookahead byte is excluded while
  pending and counted only if range normalization consumes it on resolution; no fake
  byte/allocation is used and valid paths never defer. Proven corruption/`SizeMismatch` at
  EOF/resolution releases pending reverse-filter tails with rejection precedence and accepted
  counts recomputed afterward.
- Stored LZMA2 chunks declaring more than remaining declared block compressed size follow
  route-specific recovery: strict `push`/`finish` fail `Corrupt` immediately with rollback;
  partial/sink routes recover only bytes inside declared compressed size (never reading past
  it), capped by remaining declared uncompressed size (`SizeMismatch`) and `max_out`
  (`OutputTooLarge`), failing `Corrupt` at the compressed-size boundary. EOF before it emits
  available stored bytes and `finish_partial`/`finish_sink` reports `Truncated`.
- Buffer bounds: direct unfiltered sink delivery allocates no intermediate `Vec`; Vec-returning
  `push`/`push_partial` grow drained output geometrically and clamp a fitting chunk target to
  one 2 MiB LZMA2 window (non-drained appends may exceed it). Filtered streams reuse two
  ping-pong staging buffers and filter state; logical output per staging buffer is bounded by
  one chunk window (at most 2 MiB per stage plus 15-byte BCJ tail; Delta keeps 256-byte
  history), and retained capacities may round up by Vec growth. Buffered compressed-chunk
  payload is bounded by one LZMA2 chunk header's 16-bit compressed size (at most 64 KiB);
  fallback working data is bounded by the smallest of chunk unpack size, remaining `max_out`,
  and remaining declared block size, never reading past supplied input or writing past its
  output cap. Buffers are reused across chunks, not accumulated per call/stream.

## XZ encoding and filters

```blood
let preset: xz.LzmaOptions = xz.preset(6u64, false)?
let base: xz.EncodeOptions = xz.EncodeOptions {
    check: xz.Check.Sha256,
    lzma: preset,
    block_size: 1_048_576u64,
}
let opts: xz.EncodeOptions = xz.EncodeOptions.with_filters(base, [
    xz.Filter.delta(4u32)?,
    xz.Filter.bcj(xz.Bcj.X86, 0u32)?,
])?
let archive: Vec<u8> = xz.compress_with(input, opts)?
```

`compress(input)` stays infallible: one block for non-empty input with CRC64, LZMA2 preset 6,
and a sized header; inputs above 4,294,967,295 bytes use stored chunks in that block.
**`compress_with` migration:** it now returns `fails { EncodeError }` because options, filters,
splits, header modes, and index sizes are validated; add `?` or handle `EncodeError`
(`Options(OptionError)`, `Filters(FilterError)`, `InvalidSplits`, `InvalidIndexSize`,
`InvalidHeaderMode`). Existing `EncodeOptions { check: ... }` literals default remaining fields.

**`EncodeOptions` Copy usability:** intentionally `@derive(Copy)` (including `LzmaOptions` and
`BlockFilters`) so option values reuse by value and through generic `T: std.Copy` bounds without
cloning. Defaults: `check: Check.Crc64`, `lzma: LzmaOptions.default()` (preset 6),
`block_size: 0` (one block), `filters: BlockFilters {}`, `header: BlockHeaderMode.Sized`;
`with_filters` appends LZMA2, `with_chain` matches a validated `Chain`, and
`BlockFilters.from_filters`/`from_chain` build `filters`. `LzmaOptions` fields (`dict_size`,
`lc`, `lp`, `pb`, `mode`, `nice_len`, `mf`, `depth`) match XZ Utils 5.8.4 presets 0-9e; ranges:
dictionary 4 KiB..1.5 GiB, `lc`/`lp`/`pb` 0..4 with `lc + lp <= 4`, `nice_len` 2..273, `depth`
up to `2^32-1`; validation fails `OptionError`.

The encoder uses adaptive LZMA2 chunks with dictionary/state continuity, stored-run coalescing,
stored fallback when compression is not smaller, and checks over original input. Per-block, raw,
and LZMA_Alone calls reject input above 4,294,967,295 bytes (`OptionError.InputTooLarge`);
`compress_with` can split larger inputs across blocks with `block_size`, and `StreamEncoder` is
not 4 GiB-capped. Multi-block helpers (`plan_blocks`/`plan_blocks_even`, `encode_block`/
`with_chain`, `encode_blocks`/`with_splits`, header/index/footer/trailer builders,
`assemble_stream`) use `BlockRecord`/`EncodedBlock`; `BlockHeaderMode` selects `Unsized`
(xz `-T1`), `Sized`, or `Reserved` (xz `-T0/-TN`).

`Filter.delta(distance)` accepts 1..=256, `Filter.bcj(kind, start_offset)` requires architecture
alignment (`X86`, `PowerPc`, `Ia64`, `Arm`, `ArmThumb`, `Sparc`, `Arm64`, `RiscV`), and
`Filter.lzma2(prop)` accepts 0..40. `validate_chain`/`Chain.new` accept 1..=4 encoding-order
filters: final LZMA2, preceding Delta/BCJ, at most three size-changing; `Chain` exposes
forward/reverse/in-place transforms, `Filter` validates/encodes properties and transforms, and
`Transform.new/push/finish/pending` preserves tails across chunks and flushes at `finish`.
Invalid properties, alignments, chains, or transforms fail `FilterError`.

## Streaming encoding

```blood
let enc: xz.StreamEncoder = xz.StreamEncoder.new(xz.EncodeOptions.default())?
let out: Vec<u8> = Vec.new<u8>()
let n: u64 = xz.StreamEncoder.push(mut enc, chunk, mut out)
let f: u64 = xz.StreamEncoder.flush(mut enc, mut out)
let tail: u64 = xz.StreamEncoder.finish(mut enc, mut out)
```

`StreamEncoder.new(options)` creates an encoder for one complete stream with one unsized block
(empty input emits an empty stream); `block_size`/`header` are ignored, while `check`, `lzma`,
and `filters` are honored. `push` appends available bytes, `flush` closes the current chunk,
`finish` appends padding/check, index, and footer and is idempotent; `header(enc)` returns the
stream header and `finished(enc)` reports completion. These methods do not fail and chunk
boundaries do not change output. Short inputs up to `min(dict_size, 1 MiB)` buffer in a prelude
for byte-identical `encode_block` parity; longer inputs stream through the sliding window.
Memory is bounded by dictionary, current chunk, lookahead/coalescing, and prelude buffers;
stream length is not capped at 4 GiB.

`StreamEncoder.new_block(options)` omits stream header/index/footer and emits one unsized block
via `push`/`flush` plus `finish_block(mut enc, mut out) -> BlockRecord` (idempotent); assemble
multi-block streams from `encode_stream_header(check)` (or `header(enc)`), block frames, and
`encode_stream_trailer(records, check)`; `finish` delegates to `finish_block`.

`RawEncoder.new_lzma2(options, filters)`/`new_lzma1(options, filters)` stream raw LZMA2/LZMA1
with validated Delta/BCJ filters; `new_lzma_alone(options)` emits the 13-byte unknown-size
header and LZMA1 end marker. Constructors fail `EncodeError`; `push`/`flush`/`finish` do not
fail (`flush` returns 0 for LZMA1/Alone), `finish` appends the end marker/header and is
idempotent, and `finished(enc)` reports completion with the same chunk independence and
short-input parity prelude.

## Legacy formats and raw decoding

`.lzma` (known or `LZMA_UNKNOWN_SIZE` with end marker) uses `lzma_decompress`/`_with`/`_into`;
lzip `.lz` v0/v1 supports concatenated members and CRC32 with `lzip_decompress`/`_with`/`_into`
and `lzip_magic`; both use `LegacyOptions` (`max_out`/`max_dict` 64 MiB, `max_streams` 65,536,
`single_stream` false). `.lzma` trailing fails `TrailingData` unless `single_stream`; lzip
leaves non-LZIP trailing data after a complete member unconsumed, rejects partial/malformed next
headers, and stops after the first member under `single_stream`; lzip dictionaries are
4 KiB..512 MiB. Raw LZMA decode uses `lzma1_decompress*` with `Lzma1Options` (`max_out`/`max_dict`
64 MiB defaults, `dict_size`, lc/lp/pb, `uncompressed_size`/`LZMA_UNKNOWN_SIZE`, `single_stream`)
and `lzma2_decompress*` with `Lzma2Options`; query helpers via `blood map pkg/xz/xz --docs`.

Incremental constructors are `new_lzma`, `new_lzip`, `new_raw_lzma1(options, dict_size, props,
known_size)`, and `new_raw_lzma2(options, dict_size)`. Raw LZMA1 known size above `max_out` fails
`OutputTooLarge`; `LZMA_UNKNOWN_SIZE` requires an end marker; `.lzma` expects its 13-byte header
via `push_partial`; raw LZMA2 starts at its first control byte. `LegacyStreamOptions` caps
`max_out`/`max_dict` 64 MiB, `max_streams` 65,536, `max_memusage` `u64.MAX` (dictionary + fixed
LZMA1 base 65,984 or LZMA2 base 66,168 bytes), `single_stream` false, and `ignore_check` false
(skips lzip CRC32 only; size fields remain checked). `push_partial` decodes one batch bounded by
`LEGACY_STREAM_OUTPUT_CHUNK` (64 KiB); `pump_partial` continues retained input without adding
more and does not resolve deferred exact-end corrupt raw LZMA2; `finish_partial` declares EOF,
resolves that deferred state without lookahead, and decodes remaining complete symbols or
truncated LZMA2/raw payload before `Truncated`/`TrailingData`/`Corrupt` or check/size errors. A
corrupt raw LZMA2 chunk ending exactly at a non-EOF boundary waits for the next nonempty push
(one real lookahead byte, counted only if range normalization consumes it on resolution) or EOF,
retaining bounded rolled-back state without fake bytes/allocation; valid paths never defer.
Complete output before an error stays in `out` (no rollback); errors mark the decoder failed and
later calls fail `Corrupt`. `finished(d)` reports completion/EOF acceptance; `consumed(d)` counts
input bytes monotonically: deferred raw LZMA2 chunks count committed framing until resolved,
partial control/header EOF bytes count available bytes, and failed/truncated compressed payloads
commit only bytes advanced by the range coder (clean 1..4-byte prefixes consume available bytes;
invalid first range bytes consume none; lookahead counts only when range normalization consumes
it). Unread trailing/read-ahead bytes are excluded. `.lzma`/raw trailing fails `TrailingData`
unless `single_stream`.

`LzmaDecoderState` provides advanced incremental raw chunk decoding (`blood show --docs
xz.LzmaDecoderState`); `decode_chunk_partial` with `max_unpack == 0` is a no-op (empty result, no
output, no lookahead/state advance). One-shot raw/alone encode entry points validate through
`LzmaOptions`/`OptionError`; prefer `RawEncoder` for bounded streaming.

## Tests

```sh
blood check pkg/xz/
blood test pkg/xz/
blood lint pkg/xz/
```
