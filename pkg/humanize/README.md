# humanize

Pure-Blood compact English formatting for dates, date ranges, relative times,
grouped integers, short-scale numbers, and percentages (`caps: []`, no FFI, no
dependencies). All functions are total and non-trapping, including on
`std.i32.MIN`, `std.i64.MIN`, `std.u64.MAX`, and non-finite `f64` values.

## Usage

```blood
let d = std.time.date(2026, std.time.Month(12), std.time.Day(5))?
let label = humanize.date_short(d)                        // "Dec 5"
let when = humanize.relative_time(std.time.seconds(-180)) // "3 minutes ago"
let count = humanize.grouped_u64(1_234_567u64)            // "1,234,567"
let short = humanize.compact_u64(1_570_000u64)            // "1.57M"
let pct = humanize.percent(3.6)                           // "3.6%"
```

## API

### Dates and relative time (`date.blood`)

- `weekday_narrow(w: std.time.Weekday) -> str`: one-letter ASCII English
  weekday label, Monday through Sunday (`"M"`..`"S"`).
- `month_narrow(m: std.time.Month) -> str`: one-letter ASCII English month
  label, January through December (`"J"`..`"D"`).
- `date_short(d: std.time.Date) -> str`: three-letter English month and
  unpadded day (`"Dec 5"`, `"Dec 29"`).
- `date_range(start: std.time.Date, end: std.time.Date, separator: str = "-") -> str`:
  compact range across same day (`"Dec 20"`), same month (`"Dec 20-26"`), same
  year (`"Nov 29-Dec 4"`), or different years (`"Dec 29, 2026-Jan 4, 2027"`).
  Swaps endpoints when `start > end`, inserts `separator` verbatim with no extra
  spaces, and prints years as unpadded signed decimal (including negative `i32`
  years).
- `relative_time(delta: std.time.Duration) -> str`: formats negative deltas as
  `"... ago"`, positive deltas as `"in ..."`, and magnitudes under 60 seconds as
  `"just now"`. Call `humanize.relative_time(std.time.between(now, target))` to
  compare two timestamps (`std.time.between` clamps at ~292 years). Uses exact
  integer floor on whole seconds with no weeks unit; months and years use fixed
  30-day and 365-day approximations (`360..=364` days clamp to 11 months).

### Numbers and percentages (`number.blood`)

- `grouped_u64(n: u64) -> str` and `grouped_i64(n: i64) -> str`: decimal
  integers with ASCII `","` every three digits and ASCII `"-"` for negatives.
- `compact_u64(n: u64) -> str` and `compact_i64(n: i64) -> str`: exact integer
  rounding to 3 significant digits (half away from zero), trailing fractional
  zeros trimmed, uppercase short-scale suffixes `K`, `M`, `B`, and `T` with
  carry across boundaries (`999_500 -> "1M"`). Values below `1_000` stay plain
  digits; values at or above `10^15` stay on `T` rounded to whole trillions
  (`std.u64.MAX -> "18446744T"`).
- `compact_f64(x: f64) -> str`: compact formatting of the exact binary64 value
  (half away from zero). Returns `"NaN"`, `"inf"`, and `"-inf"` verbatim, and
  normalizes `-0.0` and negatives rounding to zero to `"0"`. Magnitudes below
  `1_000` use 2 decimal places under `10`, 1 under `100`, and 0 under `1_000`
  (`999.5 -> "1K"`). Magnitudes at or above `1e18` (or rounding to `1_000_000T`)
  fall back to `std.text.fmt_f64_sci` with 2 decimal places.
- `percent(value: f64, options: PercentOptions = PercentOptions {}) -> str`:
  formats `value` already in percentage points (`3.6 -> "3.6%"`).
  `PercentOptions` configures `decimals: u8 = 1u8` (clamped to `18`),
  `sign: SignStyle = .NegativeOnly` (`NegativeOnly` or `AlwaysNonZero`), and
  `minus: MinusStyle = .Ascii` (`Ascii` `U+002D` or `Unicode` `U+2212`).
  Values whose rounded digits are all zero omit any sign (`"0.0%"`). Non-finite
  values omit `"%"` (`"NaN"`, `"inf"` / `"+inf"`, `"-inf"` / `"\u{2212}inf"`).

## Limitations

Output is fixed to English, ASCII grouping commas, and short-scale suffixes;
there is no locale selection or byte-size formatting.

## Tests

```sh
blood check pkg/humanize/
blood test pkg/humanize/
```
