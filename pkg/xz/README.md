# xz

Pure-Blood, zero-`unsafe` XZ stream codec with no capabilities (`caps: []`) and no FFI.

## Decoder

```blood
let bytes: Vec<u8> = xz.decompress(input, max_out)?
let decoded: xz.Decoded = xz.decompress_consumed(input, xz.Options { max_out: 16_777_216u64 })?
```

- `decompress(input: [u8], max_out: u64) -> Vec<u8> fails { Error }` — one-shot decode; `max_out` is a hard cap on decoded bytes appended (`0` admits only empty output).
- `decompress_with(input, options: Options) -> Vec<u8> fails { Error }` — explicit limits and policies.
- `decompress_into(input, options: Options, mut out: Vec<u8>) -> u64 fails { Error }` — appends to `out` and returns bytes appended; `max_out` bounds only the new bytes, and `out` is restored to its prior length on error.
- `decompress_consumed(input, options: Options = Options {}) -> Decoded fails { Error }` — one-shot decode returning `bytes`, `consumed` input bytes, and the first `unsupported_check` warning.
- `decompress_consumed_into(input, mut out: Vec<u8>, options: Options = Options {}) -> DecodedInto fails { Error }` — appends to `out` and returns `written`, `consumed`, and `unsupported_check`; `out` is restored on error.
- `Options.default()` — default options below.

`Options` defaults (hard caps and policies): `max_out = DEFAULT_MAX_OUT` (64 MiB, `0` admits only empty output), `max_dict = DEFAULT_MAX_DICT` (64 MiB), `max_blocks = DEFAULT_MAX_BLOCKS` (65,536), `max_memusage: Option<u64> = .None` (unlimited per-block decoder memory: base + LZMA2 fixed/dictionary + Delta/BCJ overhead), `single_stream = false` (stop after the first stream and ignore trailing bytes), and `check_policy: CheckPolicy = .Verify`.

`CheckPolicy` selects integrity-check handling: `.Verify` (default) verifies supported checks and fails `UnsupportedCheck` on unsupported check IDs; `.AllowUnsupported` verifies supported checks and decodes unsupported check IDs unverified, reporting the first ID in `unsupported_check`; `.Ignore` skips payload check verification for supported and unsupported check IDs, like `xz --ignore-check`, while stream header, block-header, index, and footer checks still apply and no warning is reported.

Decoding is in-memory and bounded: memory is proportional to decoded output plus LZMA2 probability state and filter history, and no allocation is made from declared sizes. History for LZMA matches lives in the output buffer, so `max_dict` is a policy cap on the filter's declared LZMA2 dictionary size; `xz -9` (64 MiB dictionary) fits the default.

### Supported XZ subset

- Stream header/footer magic, flags, header CRC32, footer CRC32, Backward Size, index CRC32, and footer/header stream-flag agreement.
- Single or concatenated XZ streams with optional four-byte-aligned zero stream padding between/after streams; trailing garbage and misaligned padding fail `TrailingData` unless `single_stream` stops at the first stream.
- Multi-block streams and multi-record indexes: block header CRC32, optional compressed/uncompressed sizes (nonzero declared Compressed Size is validated immediately after its VLI), reserved block flags/padding rejected as `UnsupportedFilter`, index record validation `unpadded_size = header + compressed + check`, and block bounds.
- Filter chains of 1..4 filters: a final LZMA2 filter (`0x21`, property 0..40) preceded by optional Delta (`0x03`, distance 1..256) and BCJ (x86, PowerPC, IA64, ARM, ARMThumb, SPARC, ARM64, RISC-V with aligned start offsets) filters. Invalid properties, unknown filters, misaligned starts, or bad chain order fail `UnsupportedFilter`. Stored and compressed LZMA2 chunks (reset modes 0..3) use bounded history; after LZMA2 decoding, Delta/BCJ filters are reversed in chain order before payload check verification.
- Integrity checks: `None` (0), `CRC32` (1), `CRC64` (4, CRC-64/XZ), and `SHA-256` (10). Unsupported check IDs fail `UnsupportedCheck` under `CheckPolicy.Verify`; `CheckPolicy.AllowUnsupported` and `CheckPolicy.Ignore` admit them as described above.

Refused explicitly with named `Error` variants: unknown check IDs (`UnsupportedCheck`), unsupported filters/options/reserved flags/padding (`UnsupportedFilter`), dictionary or memory caps (`DictionaryTooLarge`), output caps (`OutputTooLarge`), block caps (`TooManyBlocks`), declared/actual size mismatches (`SizeMismatch`), index/footer agreement (`IndexMismatch`, `FooterMismatch`), header/block/index/footer CRCs, block/buffer truncation (`Truncated`), malformed framing/VLIs (`Malformed`), corrupt LZMA2 streams (`Corrupt`), integrity mismatches (`ChecksumMismatch`), bad magic (`BadMagic`, `BadFooterMagic`), and trailing bytes/padding (`TrailingData`).

### Incremental decode

```blood
let dec: xz.StreamDecoder = xz.StreamDecoder.new(xz.Options {})
let n: u64 = xz.StreamDecoder.feed(mut dec, fragment, mut out)?
let summary: xz.StreamDecoder.Summary = xz.StreamDecoder.finish(move dec)?
let consumed: u64 = summary.consumed
let warnings: xz.UnsupportedWarnings = summary.unsupported_warnings
```

`StreamDecoder` validates the XZ framing, indexes, footers, checks, and filter chains across arbitrary input fragments, appending newly decoded bytes to `out`. `feed(mut d, input, mut out) -> u64` returns bytes appended and may be called with any fragment size; drained output grows geometrically bounded by one maximum 2 MiB LZMA2 chunk. `is_finished(d)` becomes true once a `single_stream` decoder reaches its first stream end (`feed` then returns 0 without consuming trailing bytes until finish). Strict failures are terminal: a failed `feed` marks the decoder failed and restores `out` to its entry length. Trailing non-magic bytes after a complete stream and padding fail immediately as `TrailingData` across fragments; a mismatching partial next-stream header fails `TrailingData`, matching magic with `Truncated`, and misaligned padding `TrailingData` (matching one-shot `xz.blood`). The `feed` verb matches `Transform.feed`; `finish(move d) -> StreamDecoder.Summary fails { Error }` consumes the decoder like `Transform.finish`, emits no bytes (filter tails flush at each block's end marker), validates complete streams and padding, and returns `Summary { consumed, unsupported_warnings }`. Read `consumed(d)` or `unsupported_warnings(d)` before calling finish when they are needed on failure. `Options` selects limits and `check_policy`, `max_memusage`, and `single_stream`. Probability state is retained per block; decoded work grows on demand through `lzma_ensure_cap_limited`, bounded by decoded bytes, the block output budget and declared size, dictionary plus trim slack, and one chunk or stored append, so no allocation is made from declared sizes. Equal blocks reuse bounded retained work capacity up to twice the useful cap or dictionary size without resizing or copying history.

#### Partial-output and direct-sink decoding

`feed_partial(mut d, input, mut out) -> u64 fails { Error }` and `finish_partial(move d, mut out) -> StreamDecoder.Summary fails { Error }` keep completed output emitted before an error visible in `out`, release pending Delta/BCJ filter tails for proven corruption errors (`Corrupt`/`SizeMismatch`), and match `liblzma` timing for trailing streams and corrupt chunks. Post-stream non-padding bytes buffer as a candidate next-stream header and are classified at the complete 12-byte header or EOF: an incomplete non-matching prefix fails `TrailingData`, matching magic fails `Truncated` at EOF, a complete candidate with mismatching magic fails `TrailingData` (matching one-shot `xz.blood`), and misaligned stream padding fails `TrailingData`. A malformed complete compressed LZMA2 chunk at an exact input boundary defers fallback without allocating or peeking until the next nonempty feed supplies one real lookahead byte or `finish_partial`/`finish_sink` resolves EOF; a stored chunk exceeding remaining declared block Compressed Size or Uncompressed Size recovers only the valid prefix (bounded by both declared limits and `max_out`) and fails at the declared boundary (`Corrupt` for Compressed Size, `SizeMismatch` for Uncompressed Size); EOF before the boundary keeps the available stored prefix and `finish_partial` reports `Truncated`. On EOF inside a compressed chunk, `finish_partial` decodes every complete symbol available from the buffered partial payload into `out` (bounded by `max_out` and declared block size), including a symbol whose final bit ends exactly at the input boundary before the next range-normalization byte, before reporting `Truncated`/`Corrupt`, without reading past the supplied input. Strict `feed` never defers or peeks: trailing mismatches and malformed chunks fail immediately and roll back `out` to its entry length.

Direct-sink decoding delivers output synchronously without an intermediate buffer: `feed_sink_events<E: std.Storable>(mut d, input, on_event) -> Result<u64, StreamDecoder.SinkError<E>>` calls `on_event` with `StreamDecoder.SinkEvent.Output { data }` slices valid only during the callback and `StreamDecoder.SinkEvent.Warning { id, consumed, decoded }` when a stream header records an unsupported check under `CheckPolicy.AllowUnsupported`. `feed_sink<E: std.Storable>(mut d, input, sink)` is the output-only wrapper and ignores warning events while keeping warning counters. `finish_sink<E: std.Storable>(move d, sink) -> Result<StreamDecoder.Summary, StreamDecoder.SinkError<E>>` is the consuming sink counterpart to `finish_partial`; a successful finish delivers no slices because filter tails flush at each block end marker. Rejecting an event or slice excludes it from `accepted`, stops immediately with no further callbacks, and marks the decoder terminally failed; `StreamDecoder.SinkError<E>.Sink { error, accepted }` reports the sink rejection with the logical bytes accepted during that call, while `.Decode { error, accepted }` reports decoder errors with the accepted prefix. Accepted counts slices that returned `Ok` during the call, not physical bytes persisted; a sink that writes part of a slice and then returns `Err` should carry physical progress in `E`. Warning counters and the first warning ID are recorded before dispatching a `Warning` event so a rejected warning is still counted. Subsequent calls on a failed decoder return `.Decode { error: Corrupt, accepted: 0 }` without invoking callbacks. Corrupt-chunk fallback and EOF partial-chunk finish commit only range-coder-advanced compressed bytes to `consumed(d)`: a valid 1..4-byte payload prefix counts its available bytes, a nonzero first range byte counts none, and a lookahead byte counts only when range normalization consumes it.

### Raw LZMA1 and LZMA2 decoding

```blood
let raw1: Vec<u8> = xz.decode_lzma1_raw(input, xz.Lzma1Options {})?
let raw2: Vec<u8> = xz.decode_lzma2_raw(input, xz.Lzma2Options { dict_size: 4096u64 })?
let res: xz.DecodeResult = xz.decode_lzma2_raw_into(input, mut out, xz.Lzma2Options { single_stream: true })?
```

`decode_lzma1_raw` / `decode_lzma1_raw_into` decode raw LZMA1 streams with `Lzma1Options` (`max_out`, `max_dict`, `dict_size`, `lc`/`lp`/`pb`, `uncompressed_size: Option<u64> = .None`, `single_stream`); `.None` requires an end-of-payload marker, while `.Some(size)` accepts the marker as optional after exactly `size` bytes (LZMA1EXT semantics). `decode_lzma2_raw` / `decode_lzma2_raw_into` decode raw LZMA2 streams with `Lzma2Options` (`max_out`, `max_dict`, `dict_size`, `single_stream`). Both `_into` forms append to `out` (options last), restore `out` on error, and return `DecodeResult { consumed, written }`. Trailing input fails `TrailingData` unless `single_stream` is set. Invalid option property combinations (`lc + lp > 4` or `pb > 4`) fail `Malformed`. Dictionary caps are checked after liblzma's 4096-byte minimum and 16-byte rounding, so `dict_size = 4095` requires `max_dict >= 4096`; the LZMA2 dictionary sentinel `0xffff_ffff` and near-`u64.MAX` values are kept unrounded to avoid overflow. The range decoder rejects an initial code of 0xffff_ffff, and direct-bit `code >= range` fails `Corrupt` before shifting or reading and after the loop, while raw LZMA1 reports exhausted input as `Truncated` and LZMA2 chunks map it to `Corrupt`.

### Legacy .lzma, lzip, and incremental LZMA decoding

```blood
let alone: Vec<u8> = xz.decode_lzma_alone(input)?
let lzip: Vec<u8> = xz.decode_lzip(input)?
let dec: xz.LzmaStreamDecoder = xz.LzmaStreamDecoder.lzma_alone()
let n: u64 = xz.LzmaStreamDecoder.feed(mut dec, fragment, mut out)?
while n > 0u64 {
    n = xz.LzmaStreamDecoder.feed(mut dec, b"", mut out)?
}
let sum: xz.LzmaStreamDecoder.Summary = xz.LzmaStreamDecoder.finish(move dec, mut out)?
let raw1: xz.LzmaStreamDecoder = xz.LzmaStreamDecoder.lzma1_raw(xz.Lzma1Options { dict_size: 8_388_608u64 })?
let raw2: xz.LzmaStreamDecoder = xz.LzmaStreamDecoder.lzma2_raw(xz.Lzma2Options { dict_size: 4096u64 })?
```

`decode_lzma_alone(input, options: LzmaDecodeOptions = LzmaDecodeOptions {})` and `decode_lzma_alone_into(input, mut out, options = LzmaDecodeOptions {})` decode LZMA_Alone `.lzma` containers with a 13-byte header, known or unknown uncompressed size, an optional end marker after a known size, and strict trailing-data rejection unless `single_stream`. `decode_lzip(input, options = LzmaDecodeOptions {})` / `decode_lzip_into(input, mut out, options = LzmaDecodeOptions {})` decode lzip `.lz` v0/v1 concatenated members with CRC32 and size checks, and `has_lzip_magic(input)` detects the four-byte magic. `LzmaDecodeOptions` defaults: `max_out`/`max_dict` = `DEFAULT_MAX_OUT`/`DEFAULT_MAX_DICT` (64 MiB), `max_streams` = 65,536, `max_memusage: Option<u64> = .None` (effective dictionary plus fixed LZMA1 base 65,984 bytes for legacy/raw LZMA1 or LZMA2 base 66,168 bytes for raw LZMA2; in `LzmaStreamDecoder`, `.Some(limit)` also bounds pending buffered input as noted below), `single_stream = false`, and `check_policy: CheckPolicy = .Verify`; one-shot decoders honor all fields. For lzip CRC32, `.Verify` and `.AllowUnsupported` verify the payload CRC (CRC32 is always supported), while `.Ignore` skips lzip payload CRC verification and still validates member/data sizes and framing; `.lzma`/raw streams have no payload checks. Errors restore `out` to its prior length.

`.lzma` headers validate dictionary size as a power of two or `2^n + 2^(n-1)` (or the 32-bit sentinel `0xffff_ffff`); dictionary caps check the effective rounded dictionary size. `.lzma` known sizes at or above `2^38` fail `Malformed` and above `max_out` fail `OutputTooLarge`. The lzip dictionary-size byte has low 5 bits `b2log` (12..29) and high 3 bits `fracnum` (0..7, and must be 0 when `b2log == 12`); the dictionary size is `2^b2log - fracnum * 2^(b2log - 4)` bytes, covering 4 KiB..512 MiB. A first lzip member with fewer than 4 bytes fails `Truncated`, and 4+ bytes without the LZIP magic fail `BadMagic`. After at least one complete member, 1-3 trailing bytes matching a prefix of `LZIP` are consumed as trailing data and decoding succeeds (`consumed` includes them), any other trailing bytes are left unconsumed from the first non-matching byte, and a complete 4-byte `LZIP` magic starts another member whose partial or malformed header fails; `single_stream` stops after the first member.

`LzmaStreamDecoder` incrementally decodes raw LZMA1/LZMA2, `.lzma`, and lzip streams. Constructors are `lzma_alone(options: LzmaDecodeOptions = LzmaDecodeOptions {})`, `lzip(options = LzmaDecodeOptions {})`, `lzma1_raw(options: Lzma1Options = Lzma1Options {}, max_memusage: Option<u64> = .None)`, and `lzma2_raw(options: Lzma2Options = Lzma2Options {}, max_memusage: Option<u64> = .None)`; the raw constructors validate properties, dictionary rounding against `max_dict`/`max_memusage`, and (for `Lzma1Options`) `uncompressed_size` against `max_out`. Raw constructors honor `max_out`, `max_dict`, `dict_size`, `single_stream`, and (LZMA1) `lc`/`lp`/`pb`/`uncompressed_size`. `lzma_alone` expects its 13-byte header via feed; `lzma1_raw` starts at the LZMA1 range stream (`.None` requires an end marker); `lzma2_raw` starts at its first control byte.

`feed(mut d, input, mut out) -> u64` appends one bounded output batch and keeps unprocessed input buffered; call `feed(mut d, b"", mut out)` in a loop until it returns 0 before feeding the next fragment, since it drains the next bounded step of buffered input/output and returns 0 when no more buffered output can be produced without more input or finish (or when `is_finished(d)` is true). When `max_memusage` is `.Some(limit)`, `feed` also checks pending unread input (`unconsumed + input.len()`) before appending to the internal input buffer against `max(floor, limit - (dict + base))`, where `floor` is 65,600 bytes (64 KiB plus 64-byte lookahead) for `.lzma`/lzip/raw LZMA1 and 131,072 bytes (64 KiB chunk plus 64 KiB fragment) for raw LZMA2, so exact `dict + base` caps accept drained fragments up to 64 KiB; consumed prefixes are compacted with up to 25% buffer-capacity slack, the bound is re-checked when a `.lzma` or lzip header selects a dictionary size, and exceeding it marks the decoder failed with `Error.DictionaryTooLarge`. When `max_memusage` is `.None`, buffered input is not capped. The per-call target is 64 KiB (`LZMA_STREAM_OUTPUT_CHUNK`): LZMA1 can overshoot by up to 272 bytes for one match (`LZMA_MAX_MATCH - 1`), LZMA2 stored chunks stop at the target, and a complete raw LZMA2 compressed chunk is decoded atomically up to 2 MiB (`LZMA2_MAX_UNPACK`) and may add to preceding stored output from the same call. `finish(move d, mut out) -> LzmaStreamDecoder.Summary fails { Error }` declares EOF, loops draining all buffered input/output in those batches, validates lzip trailers/EOF truncation, consumes the decoder, and returns cumulative `consumed` input bytes plus bytes appended to `out` by finish. Complete output before an error stays in `out`, and a failed call marks the decoder terminally failed (later calls fail `Corrupt`). `is_finished(d)` reports completion/strict EOF acceptance, and `consumed(d)` counts input bytes monotonically. At an exact-end corrupt raw LZMA2 chunk, fallback waits without allocating or consuming a fake byte until the next nonempty feed supplies one real lookahead byte or finish resolves EOF; an empty feed does not resolve the wait. History grows on demand from decoded output only: `.lzma` headers claiming large uncompressed sizes or dictionaries and lzip headers with large dictionaries do not grow history upfront. `.lzma`/raw trailing fails `TrailingData` unless `single_stream`.

Not supported: XZ streams larger than the caller's limits.

## Inspection and block decode

```blood
let info: xz.FileInfo = xz.inspect(input)?
let limited: xz.FileInfo = xz.inspect(input, .Some(8_388_608u64))?
let detail: xz.BlockDetail = xz.inspect_block(input, info.blocks[0u64])?
let block_bytes: Vec<u8> = xz.decode_block(input, info.blocks[0u64])?
```

`inspect(input: [u8], max_memusage: Option<u64> = .None) -> FileInfo fails { InspectError }` parses
whole-file metadata from stream headers, indexes, and footers only: stream and block offsets/sizes,
stream padding, and a bitmask of observed check IDs. `FileInfo.streams` and `FileInfo.blocks`
carry 1-based stream/block numbers and raw 4-bit check IDs (`0..=15`, usable with
`Check.name_for_id` / `Check.size_for_id`); totals use `streams.len()` / `blocks.len()`. It validates
stream-header/footer/index CRCs, stream flags, index records, padding, and stream boundaries, but
does not parse block headers or decode payload bytes and does not verify payload checks (like
`xz --list`).

`max_memusage` caps native liblzma `lzma_index_memusage` accounting while scanning indexes backwards
(`.None`, the default, disables the check). Before each stream's index records are materialized
it checks the suffix streams already scanned plus the current stream, so `MemoryLimit(required)`
reports the required bytes at the failing backward-scan step and covers backward-scan peaks.
The record count is bounded by the index byte length and checked against `max_memusage` before any
records are materialized; after `max_memusage`, backing block space (at least 8 padded bytes per
record after the 12-byte stream header) and the index CRC-32 are validated, and cumulative padded
block size is checked against that backing space before each `BlockRecord` is pushed. This limit is **index accounting and record materialization only, not an RSS
bound**: caller input storage, returned vectors, and total process memory are not limited by it.
`InspectError` has `EmptyFile`, `TooSmall`, `InvalidFormat`, `Corrupt`, `UnsupportedOptions`, and
`MemoryLimit(required)`.

`inspect_block(input: [u8], block: BlockInfo) -> BlockDetail fails { InspectError }` parses one
block's header and check field metadata; `block` is expected to come from `inspect`, while bounds
are still validated against `input`. It validates header CRC and reports header size, `has_compressed_size` /
`has_uncompressed_size`, compressed size, decoded filters (`FilterInfo.Lzma2 { dict_size }`,
`FilterInfo.Delta { distance }`, or `FilterInfo.Bcj { kind, start_offset }`), liblzma
filter-chain spelling, payload check value hex (`check_value: Option<str>`, `.None` when there
is no check; all 4-byte and 8-byte checks are little-endian integers printed as fixed-width
lowercase hex, while 16-, 32-, and 64-byte checks use stream byte order), minimum XZ Utils version,
and
`memusage: Option<u64>` (decoder memory accounting, `.None` when the chain shape is invalid).
Like `xz --list`, metadata inspection accepts block chains that would be refused by decoding
(for example a misaligned BCJ start) and reports their metadata.

`decode_block(input: [u8], block: BlockInfo, options: Options = Options {}) -> Vec<u8> fails { Error }`
decodes one independently addressable block described by `block` (expected from `inspect`) from
complete archive bytes; bounds are still validated against `input`. It validates the block header
CRC/flags with the shared strict parser, filter chain, declared/index sizes, block padding, reverse
transforms, payload check, dictionary and `max_memusage` caps, `max_out`, and exact uncompressed
size, without decoding other blocks or reading the stream index/footer. `options.max_blocks` and
`options.single_stream` are ignored because this decodes exactly one block; `max_out`, `max_dict`,
`max_memusage`, and `check_policy` apply. `options.check_policy` follows the stream decoder:
`.Verify` fails `UnsupportedCheck`, `.AllowUnsupported` decodes unsupported checks unverified, and
`.Ignore` skips payload check verification. Refusals use named `Error` variants.

Tests: `pkg/xz/inspect_tests.blood` covers `--list`-style metadata inspection, block header/filter/check detail, backward index-memory peaks, and bounded record materialization; `pkg/xz/xz_tests.blood` covers `decode_block` and `CheckPolicy` payload handling.

## Encoder

```blood
let archive: Vec<u8> = xz.compress(input)
let archive_crc32: Vec<u8> = xz.compress_with(input, xz.EncodeOptions { check: xz.Check.Crc32 })?
let filtered: xz.BlockFilters = xz.BlockFilters.from_filters([
    xz.Filter.delta(4u32)?,
    xz.Filter.bcj(xz.Bcj.X86, 0u32)?,
])?
let multi: xz.EncodeOptions = xz.EncodeOptions {
    check: xz.Check.Sha256,
    lzma: xz.preset(6u64)?,
    block_size: .Some(1_048_576u64),
    filters: filtered,
    header: xz.BlockHeaderMode.Sized,
}
let framed: Vec<u8> = xz.compress_with(input, multi)?
```

`compress(input)` stays infallible: one block for non-empty input with CRC64, LZMA2 preset 6, a sized header, and no prefix filters; inputs of 1–8 bytes and inputs above 4 GiB emit stored chunks in that block. `compress_with(input, options: EncodeOptions) -> Vec<u8> fails { EncodeError }` validates options, filters, block sizes, and framing and returns named `EncodeError` variants: `InvalidOptions(LzmaOptions.Error)`, `InvalidFilters(Filter.Error)`, `InvalidBlockSize`, `InvalidBlockRecord`, `InvalidIndexSize`. `EncodeError.InvalidOptions(.InputTooLarge)` also refuses a single block above 4,294,967,295 bytes, so split larger inputs with `block_size`.

`EncodeOptions` defaults (`EncodeOptions.default()` / `EncodeOptions {}`): `check: Check.Crc64`, `lzma: LzmaOptions {}` (preset 6), `block_size: .None` (one block for non-empty input; `.Some(n)` splits non-empty input into independently encoded blocks of at most `n` bytes; `.Some(0)` fails `InvalidBlockSize`), `filters: BlockFilters.empty()`, and `header: BlockHeaderMode.Sized`. `EncodeOptions` is not `Copy` (exceeds the 64-byte copy limit); `LzmaOptions`, `BlockFilters`, and the enums stay `Copy`. Existing `EncodeOptions { check: ... }` literals keep compiling; update exhaustive patterns without `..`.

Multi-block framing pieces are public: `encode_stream_header(check) -> [u8; 12]`, `encode_block(input, options) -> EncodedBlock fails { EncodeError }`, and `encode_stream_trailer(blocks: [BlockRecord], check) -> Vec<u8> fails { EncodeError }` assemble a stream from independent blocks; `EncodedBlock` carries `bytes` and `info: BlockRecord { unpadded_size, uncompressed_size }`. `encode_stream_trailer` refuses records with `unpadded_size` outside `5..=0x7fff_ffff_ffff_fffc` (liblzma `UNPADDED_SIZE_MIN`), `uncompressed_size` at or above `2^63`, cumulative padded or uncompressed sizes above `2^63 - 1` (`InvalidBlockRecord`), or an index, Stream Footer Backward Size above `u32.MAX`, or total stream size above `2^63 - 1` (`InvalidIndexSize`). `BlockHeaderMode` selects `Unsized` (xz `-T1`, sizes omitted), `Sized` (default, sizes included with minimal padding), or `Reserved` (sizes included with xz multithreaded `-T0/-TN` reserved header space based on `block_size` or the LZMA2 dictionary size).

`BlockFilters.from_filters(filters)` accepts up to three Delta/BCJ prefix filters before LZMA2 (which is appended automatically) and returns a `Copy` `BlockFilters`; `BlockFilters.len(filters)` reports its count and `BlockFilters.empty()` is the empty constructor (its fields are private). `Filter.delta(distance)` accepts 1..=256, `Filter.bcj(kind, start_offset)` requires architecture alignment, and `Filter.lzma2(prop)` accepts 0..40; invalid properties, alignments, chains, or transforms fail `Filter.Error`. Checks cover the original uncompressed bytes even when prefix filters transform the payload.

```blood
let opts: xz.LzmaOptions = xz.preset(6u64)?
let fast: xz.LzmaOptions = xz.preset(3u64, .Extreme)?
let raw: Vec<u8> = xz.encode_lzma2_raw(input, opts)?
let raw1: Vec<u8> = xz.encode_lzma1_raw(input, opts)?
let alone: Vec<u8> = xz.encode_lzma_alone(input, opts)?
```

- `preset(level: u64, mode: PresetMode = .Normal)` returns the XZ Utils 5.8.4 preset table for levels `0..9`; `PresetMode.Extreme` selects the `0e..9e` variants. `LzmaOptions` defaults to preset 6 and fields are `dict_size` (4 KiB..1.5 GiB), `lc`/`lp`/`pb` (`0..4`, `lc + lp <= 4`), `nice_len` (`2..273`), `depth: Option<u32>` (`.None` selects the automatic XZ Utils depth for `match_finder` and `nice_len`; `.Some(1..=4294967295)` sets an explicit depth), `mode: LzmaMode` (`Fast`/`Normal`), and `match_finder: MatchFinder` (`Hc3`, `Hc4`, `Bt2`, `Bt3`, `Bt4`). Invalid fields and presets fail `LzmaOptions.Error` (`InvalidPreset`, `InvalidDictionary`, `InvalidLc`, `InvalidLp`, `InvalidPb`, `InvalidLcLpSum`, `InvalidNiceLen`, `InvalidDepth`; `.Some(0)` is invalid); `LzmaOptions.validate` checks the ranges.
- `encode_lzma2_raw`, `encode_lzma1_raw` (with end-of-payload marker), and `encode_lzma_alone` (13-byte unknown-size header plus LZMA1 end marker) accept `options: LzmaOptions = LzmaOptions {}` (preset 6 defaults); inputs above 4,294,967,295 bytes fail `LzmaOptions.Error.InputTooLarge`.
- The encoder uses adaptive LZMA2 chunks with dictionary/state/probability continuity, stored-run coalescing, and stored fallback when compression is not smaller. Inputs of 1–8 bytes and inputs above 4 GiB in `compress` emit stored chunks directly; all other inputs use the configured match finder and parser.
- Symbols are literals (normal and matched), new matches, long rep-distance matches (`rep0`..`rep3`), and short 1-byte `rep0` matches. Fast mode uses bounded greedy/lazy parsing with a one-position read-only lookahead cache; normal mode uses a bounded optimal parser. No allocations depend on untrusted size claims, and every output stream is standard XZ verified with XZ Utils `xz -t` and `xz -dc`.

## Streaming encoder

```blood
let enc: xz.StreamEncoder = xz.StreamEncoder.new(xz.EncodeOptions { check: xz.Check.Crc64 })?
let out: Vec<u8> = Vec.new<u8>()
let _: u64 = xz.StreamEncoder.feed(mut enc, chunk, mut out)
let _: u64 = xz.StreamEncoder.flush(mut enc, mut out)
let _: u64 = xz.StreamEncoder.finish(move enc, mut out)
```

- `StreamEncoder.new(options: EncodeOptions = EncodeOptions {}) -> StreamEncoder fails { EncodeError }` creates an incremental single-block XZ stream encoder. Options are validated (LZMA options, dictionary property, prefix filters, and `.Some(0)` block size); the encoder always emits an unsized block header (one header mode for `-T1`), so valid `block_size` and `header` values do not affect framing.
- `StreamEncoder.header(enc) -> [u8; 12]` returns the selected stream header; `StreamEncoder.feed(mut enc, input, mut out) -> u64` appends newly available compressed bytes and returns the count; `StreamEncoder.flush(mut enc, mut out) -> u64` forces buffered input into emitted LZMA2 chunks and closes the current chunk without ending the block or stream; `StreamEncoder.finish(move enc, mut out) -> u64` consumes the encoder and appends block padding, check, index, and footer (its internally generated record uses the validated ready trailer path, so `finish` stays infallible).
- `BlockEncoder` is the sealed block-only counterpart sharing the same streaming core: `BlockEncoder.new(options: EncodeOptions = EncodeOptions {}) -> BlockEncoder fails { EncodeError }`, `BlockEncoder.feed(mut enc, input, mut out) -> u64`, `BlockEncoder.flush(mut enc, mut out) -> u64`, and `BlockEncoder.finish(move enc, mut out) -> BlockRecord` produce one unsized block frame without a stream header, index, or footer for single-threaded multi-block assembly.
- Memory is bounded by the dictionary window, the active LZMA2 chunk, small lookahead/coalescing buffers, and a short-stream prelude up to `min(dictionary, 1 MiB)`. Inputs within the prelude match ordinary `encode_block` unsized output byte for byte; longer inputs are chunk-independent across arbitrary feed sizes (1 B, 257 B, 4 KiB, 64 KiB) and emitted incrementally during `feed`. Prefix filters use streaming `Transform` state and checks cover the original uncompressed bytes. Prefix BCJ filters hold back up to a few trailing incomplete-instruction bytes until more input or `finish`, so those filtered tail bytes are not emitted by `flush` (for both `StreamEncoder` and `BlockEncoder`).
- Non-EOF streaming retains `ENCODER_LOOKAHEAD_BYTES` (3345 bytes, at least `273 >= nice_len`) of lookahead past the current position so binary-tree match-finder comparisons stay full-data across feed and 2 MiB LZMA2 chunk boundaries. Explicit `flush` consumes the tail with shorter lookahead, so it clears BT match-finder hash roots in place while preserving the dictionary and LZMA2 continuation state; later chunks never inherit truncated tree order.
- `LzmaStreamEncoder` mirrors the same incremental contract for standalone streams: `LzmaStreamEncoder.lzma1_raw(options: LzmaOptions = LzmaOptions {}, filters: [Filter] = []) -> LzmaStreamEncoder fails { EncodeError }` (raw LZMA1 with end marker), `LzmaStreamEncoder.lzma2_raw(options = LzmaOptions {}, filters = []) -> LzmaStreamEncoder fails { EncodeError }` (raw LZMA2 with `0x00` end marker), and `LzmaStreamEncoder.lzma_alone(options = LzmaOptions {}) -> LzmaStreamEncoder fails { EncodeError }` (13-byte unknown-size header plus LZMA1). `LzmaStreamEncoder.feed(mut enc, input, mut out) -> u64`, `LzmaStreamEncoder.flush(mut enc, mut out) -> u64` (raw LZMA2 only; raw LZMA1 and LZMA_Alone have no mid-stream sync flush and return 0; prefix BCJ filters still hold back incomplete-instruction tail bytes until more input or `finish`), and `LzmaStreamEncoder.finish(move enc, mut out) -> u64` advance and complete the stream. Prefix Delta/BCJ filters are validated and streamed; raw LZMA1/LZMA2 accept up to three prefix filters, while LZMA_Alone accepts none.

## Checks and helpers

`crc64`, `crc64_from` (takes a seeded finalized CRC-64/XZ and input bytes, returns the finalized CRC-64/XZ, so `crc64(d) == crc64_from(0, d)`), `crc32`, `Check.{size,id,name_for_id,size_for_id}`, `lzma2_dict_size`, and `lzma2_dict_prop` are exported.

## Tests

`pkg/xz/xz_tests.blood` embeds real XZ Utils 5.8.4 fixtures: empty and stored streams, CRC64/CRC32/None/SHA-256, compressed LZMA2, multi-chunk state continuation over 3 MB output, 3-block indexes, non-default `lc=0, lp=2, pb=1`, malformed/truncated/limit/option cases, encoder compression/fallback roundtrips across chunk boundaries and checks, dictionary-continuity and rep-distance/reset-after-stored-chunk tests, and a byte truncation plus single-bit-flip sweep. `pkg/xz/preset_tests.blood` covers the preset table, option validation, dictionary rounding, and raw LZMA2/LZMA1/LZMA_Alone roundtrips across presets, match finders, contexts, dictionary sizes, and adaptive chunking. `pkg/xz/filters_tests.blood` covers Delta/BCJ transforms, streaming boundaries, properties, chain validation, and native xz 5.8.4 filter-chain archive decoding (Delta plus all eight BCJ filters, multi-block chains, max_memusage boundaries, unsupported check warnings, single-stream, and rollback). `pkg/xz/lzma2_tests.blood` covers LZMA match-copy spans, raw LZMA1/LZMA2 decode (EOS, known size, properties, limits, single-stream, trailing), `LzmaDecoderState` reset/trim/work bounds, Copy struct size budgets, batched range direct bits, and partial-chunk decode with isolated data spans, explicit lookahead, and final-bit normalization at input boundaries. `pkg/xz/stream_tests.blood` covers the strict incremental `StreamDecoder`: all checks, native filtered streams, stored chunks, drained output, concatenation/padding, single_stream, check policies and warnings, limits, finish and terminal failure semantics, truncation/mutation errors, work growth bounds and reuse, and strict trailing classification. `pkg/xz/stream_sink_tests.blood` covers partial-output and direct-sink decoding: partial feed/finish, synchronous warning events, sink rejection accounting and terminal failure, filtered truncation parity and tail release, 12-byte trailing classification, corrupt-chunk fallback deferral/lookahead consumed counts, stored-chunk Compressed and Uncompressed Size overrun recovery, reset-mode lookahead consumption, and demand-grown work bounds for tiny declared and unsized blocks on partial/sink routes. `pkg/xz/xz_tests.blood` also checks filter-header partial-output precedence across strict and partial feeds. `pkg/xz/encode_tests.blood` covers multiblock framing and explicit split assembly, prefix filter properties/order and original-data checks, defaults/validation/`EncodeOptions` clone equality, sized/unsized/reserved block headers, trailer/index bound validation, and the `CFG_MAX_INPUT` input guard. `pkg/xz/stream_encode_tests.blood` covers short-stream parity with unsized `encode_block`, feed-size independence across compaction, incremental payload emission and explicit flush, filtered streaming and checks (including round-trips through `decompress`), option/validation errors, BlockEncoder block-only and multi-block assembly, LzmaStreamEncoder raw LZMA1/LZMA2/LZMA_Alone parity and flush behavior, parser-boundary determinism, >2 MiB straddling-prefix BT ordering for Bt4 Normal and Bt2/Bt3 Fast, and explicit-flush BT root resets across straddling prefixes. External verification also covered 70 KiB–3 MB raw/compressed/mixed streams, 46-block files, all checks, and `xz -t` / `xz -dc` on encoder output for repeated text, prose, binary runs, patterned/mixed data, chunk-boundary sizes, and random fallback. `pkg/xz/legacy_tests.blood` covers one-shot `.lzma`/`lzip` containers (known/unknown sizes, header validation, CRC32/size checks, check policy and memory limits, trailing and limits, overflow-safe output and dictionary boundaries, and lzip magic-prefix conventions); `pkg/xz/legacy_stream_tests.blood` covers incremental raw LZMA1/LZMA2 and `.lzma`/lzip decoding (split/truncated prefixes, known-size clipping, deferred corrupt-chunk fallback with lookahead, consumed counts, limits, empty-feed draining, multi-batch finish draining, and demand-only history growth).

```sh
blood check pkg/xz/
blood test pkg/xz/
blood lint pkg/xz/
```
