# s3.transfer

> [!WARNING]
> **The Blood `pkg/s3/transfer` package is early pre-alpha and unaudited. Do not use it in production.** APIs will change.

Pure-Blood concurrent streaming file uploads and downloads built on `s3`, `http.Client`,
`crypto.Crypto`, `std.sys.Fs`, and `std.tasks.Tasks`. Zero FFI and zero `unsafe`.

`put_file` and `get_to_file` declare
`needs { http.Client, crypto.Crypto, std.sys.Clock, std.sys.Fs, std.tasks.Tasks }` and
`fails { s3.Error, std.sys.IoError }`. This package never opens sockets directly and declares only `caps: [.Clock, .Fs, .Scheduler]`
(depending on the pure `http` contract package, `s3`, and `schedule`).

## Usage

```blood
let uploaded = s3.transfer.put_file(client, "example-bucket", "data/archive.bin", "archive.bin")?
let meta = s3.transfer.get_to_file(client, "example-bucket", "data/archive.bin", "copy.bin")?
```

## Contracts

- **Uploads (`put_file`):** Validates `part_bytes >= 5_242_880` (5 MiB), `concurrency` in `1..=64`,
  `chunk_bytes` in `4_096..=16_777_216`, and `max_attempts` in `1..=10`. Opens `path` read-only and
  requires a regular file. Files smaller than `part_bytes` (including 0 bytes) stream as a single
  `PUT`. Larger files upload concurrently via multipart (at most `10_000` parts, checked before
  `create_multipart`) and forward `options.put.precondition` (`If-None-Match: *` / `If-Match`) to
  `complete_multipart`. When `payload_mode` is `.Signed`, each slice is SHA-256 hashed in
  `chunk_bytes` chunks using `std.crypto.Sha256` (unaudited) without buffering the file in memory.
  Short reads abort the upload with `std.sys.IoKind.UnexpectedEof`. On any part failure (or a
  `complete_multipart` failure other than `NoSuchUpload`), the multipart upload is best-effort aborted and the
  first error is returned.
- **Downloads (`get_to_file`):** Validates `part_bytes >= 65_536` (64 KiB), `concurrency` in
  `1..=64`, `chunk_bytes` in `4_096..=16_777_216`, and `max_attempts` in `1..=10`, and rejects
  `options.get.range` with `s3.Error.Kind.InvalidRange`. Stages into an exclusive sibling temporary
  file via `std.sys.AtomicFile`, flushes with `std.sys.Fs.sync(..., .Ordered)`, closes, and
  atomically renames over `path`. On any error, the temporary file is removed and any pre-existing
  `path` is left untouched.
- **Range pinning:** When `concurrency > 1`, the first request asks for `bytes=0-(part_bytes-1)`.
  HTTP `200` and single-part `206` responses finish in one round trip. Multi-part `206` responses
  keep `options.get.if_match` on the initial request, pin follow-up ranges with `If-Match` to the
  first response's validated RFC 9110 strong `ETag` (`http.is_strong_etag`), and verify exact byte
  counts. HTTP `416`, unknown totals (`*`), and missing, weak (`W/`), or malformed `ETag` values
  fall back once to an unranged `GET`.
- **Retries:** Applies to single `PUT`s, multipart part uploads, and download requests
  (`create_multipart` and `complete_or_abort_multipart` are each attempted once). Only `s3.Error`
  failures where `err.retryable` is `true` (`RateLimited`,
  `Service` with a retryable HTTP status per `http.is_retryable_status` or embedded `InternalError` / `ServiceUnavailable`, and retryable
  `Transport` failures per `http.ClientError.is_retryable()`) are retried up to `max_attempts` using
  capped exponential backoff (`schedule.sat_shl_u64`) and `std.sys.Clock.sleep`, stopping when the
  task scope is cancelled. `std.sys.IoError`, `Cancelled`, `PreconditionFailed`, TLS, and other
  non-retryable S3 errors are never retried.
