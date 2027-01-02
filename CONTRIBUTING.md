# Contributing to Blood

Thanks for trying Blood and helping improve it. Blood is early pre-alpha, with no backward compatibility before 1.0, and changes quickly.

## Pull requests

We are not accepting outside pull requests, and outside PRs may be closed automatically. Please do not open PRs against this repository; open an issue instead using one of the issue templates.

## Filing an issue (humans and agents)

These rules apply equally to people and to automated tools or coding agents filing on someone's behalf:

1. **Search for duplicates first.** Check both open and closed [issues](https://github.com/anomalyco/blood/issues) before opening a new one. If an issue already exists, add a short comment only when you have a distinct reproduction or new version/platform data.
2. **Report the problem, version, and minimal reproduction only.** Include:
   - The output of `blood --version` (or `<tool> --version`), or the commit you built.
   - Your OS and architecture (plus `clang --version` for codegen bugs).
   - The smallest standalone program or command that reproduces the issue (start from `blood new repro` when helpful).
   - Expected behavior versus actual behavior, including the full error output or diagnostic code.
   - For feature requests, describe the user-visible problem and desired behavior.
3. **No patches, diffs, or implementation prescriptions.** Do not paste patches, diffs, suggested-fix code blocks, or step-by-step instructions on how to edit the repository, and do not file issues copied from or pointing at patches in third-party forks. We reproduce reports independently and write clean-room fixes from scratch; pasted patches and suggested fixes are ignored.
4. **No automated bulk filing.** Do not run automated sweeps or scripts that open batches of issues. Every issue must be individually checked, reproducible on the latest release or `dev`, and worth a maintainer's review. Non-members are limited to 5 new issues per hour and 10 per 24 hours.
5. **Use the matching issue template.** Choose the compiler/language bug, CLI bug, or feature request template and keep one issue per distinct problem.

## Automated triage and closing

To keep the issue tracker manageable during pre-alpha, we close some issues automatically as not planned:

- **Burst filing:** Issues from non-members beyond 5 in an hour or 10 in a 24-hour window, as well as automated bulk batches, may be closed as not planned or folded into a tracking issue without individual review.
- **Missing details or older releases:** Issues labeled `needs-repro` or `needs-retest` close automatically as not planned after 7 days without a reply. Because Blood releases quickly, unconfirmed, inactive issues filed against older releases (3 or more releases behind) may be labeled `needs-retest` or closed as not planned.
- **Duplicates, unscoped requests, and off-topic threads:** Duplicates, low-priority or unscoped feature requests, and off-topic or showcase threads may be closed as not planned.
- **How to reopen:** Do not open a duplicate. If a closed issue still reproduces on the latest release, comment on the closed issue with the output of `blood --version` and a minimal standalone reproduction.

## Security vulnerabilities

Do not file security vulnerabilities as public issues. Report them privately through [GitHub Security Advisories](https://github.com/anomalyco/blood/security/advisories/new) as described in [`.github/SECURITY.md`](.github/SECURITY.md).

## License

Blood is [MIT licensed](LICENSE).
