#!/bin/sh
# tools/stage-compiler-share-test.sh — offline controls for compiler-seed-pr.sh --stamp-doc,
# release metadata parity,
# build-linux-compiler-release.sh PGO settings, and workflow snippets (share staging is tested in
# apps/bdev/release/stage_share{,_tests}.blood and apps/bdev/release/stage_share/*_tests.blood).
#
#   tools/stage-compiler-share-test.sh
#
# Deterministic offline controls only: throwaway repositories and stubbed tools on PATH.
# No compiler, no network, no writes outside the temp directory.
# Exits 0 when every control behaved, 1 naming the control that lied. POSIX sh, zero Python.
set -u
LC_ALL=C
export LC_ALL

here=$(CDPATH= cd "$(dirname "$0")" && pwd) || exit 2
root=$(CDPATH= cd "$here/.." && pwd) || exit 2
seed_pr=$root/.github/release/compiler-seed-pr.sh
rel_lib=$root/.github/release/lib.sh
rel_plan=$root/.github/release/compiler-plan.sh
win_wf=$root/.github/workflows/windows.yml
for f in "$root/README.md" "$root/skills/blood/SKILL.md" "$seed_pr" "$rel_lib" "$rel_plan" "$win_wf"; do
    [ -f "$f" ] || {
        printf 'stage-compiler-share-test: no %s\n' "$f" >&2
        exit 2
    }
done

if [ -n "${TMPDIR:-}" ]; then
    case $TMPDIR in
        /*) resolved_tmp=$(CDPATH='' cd -P -- "$TMPDIR" && pwd -P) ;;
        *)  resolved_tmp=$(CDPATH='' cd -P -- "./$TMPDIR" && pwd -P) ;;
    esac || exit 2
    [ -n "$resolved_tmp" ] || exit 2
    TMPDIR=$resolved_tmp; export TMPDIR
fi
work=$(mktemp -d "${TMPDIR:-/tmp}/stage-compiler-share-test.XXXXXX") || exit 2
[ -n "$work" ] && [ -d "$work" ] || exit 2
cleanup() {
    trap '' HUP INT TERM
    trap - EXIT
    [ ! -d "$work" ] || chmod -R u+rwx -- "$work" 2>/dev/null || true
    rm -rf -- "$work"
}
trap cleanup EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM
case $work in
    /*) resolved_work=$(CDPATH='' cd -P -- "$work" && pwd -P) ;;
    *)  resolved_work=$(CDPATH='' cd -P -- "./$work" && pwd -P) ;;
esac || exit 2
[ -n "$resolved_work" ] || exit 2
work=$resolved_work

total=0
fail=0
pass() { total=$((total + 1)); printf 'ok    %s\n' "$1"; }
bad() { total=$((total + 1)); fail=$((fail + 1)); printf 'FAIL  %s\n' "$1"; }

last_out=$work/last.out
last_err=$work/last.err
run_ok() {
    _ok_label=$1
    shift
    _ok_rc=0
    "$@" >"$last_out" 2>"$last_err" || _ok_rc=$?
    if [ "$_ok_rc" -eq 0 ]; then
        pass "$_ok_label"
    else
        bad "$_ok_label (rc=$_ok_rc: $(head -n 1 "$last_err" 2>/dev/null))"
    fi
}
run_bad() {
    _bad_label=$1
    shift
    _bad_rc=0
    "$@" >"$last_out" 2>"$last_err" || _bad_rc=$?
    if [ "$_bad_rc" -ne 0 ]; then
        pass "$_bad_label"
    else
        bad "$_bad_label (unexpected success)"
    fi
}
assert_ok() {
    _a_label=$1
    shift
    if "$@" >/dev/null 2>&1; then
        pass "$_a_label"
    else
        bad "$_a_label"
    fi
}
assert_false() {
    _af_label=$1
    shift
    if "$@" >/dev/null 2>&1; then
        bad "$_af_label"
    else
        pass "$_af_label"
    fi
}

ends_with_newline() {
    _en_file=$1
    [ -s "$_en_file" ] || return 1
    [ -z "$(LC_ALL=C tail -c 1 "$_en_file" | tr -d '\n')" ]
}
install_versions_ok() {
    _iv_file=$1
    _iv_want=$2
    awk -v want="ver=$_iv_want" '
        {
            line = $0
            sub(/^[ \t\r]+/, "", line)
            sub(/[ \t\r]+$/, "", line)
            if (line ~ /^ver=/) {
                count++
                if (line != want) bad = 1
            }
        }
        END { exit (bad || count < 1) ? 1 : 0 }
    ' "$_iv_file"
}
seed_pin_ok() {
    _sp_file=$1
    _sp_want=$2
    _sp_suffix='` (is )?pinned in `\.github/release/seed\.json`'
    _sp_bad=$(grep -oE '`v[0-9][^`]*'"$_sp_suffix" "$_sp_file" | grep -vF "\`v$_sp_want\` " || true)
    [ -z "$_sp_bad" ]
}
changed_lines() {
    awk 'FNR == NR { old[NR] = $0; n = NR; next }
        {
            if (FNR > n) extra = 1
            if ($0 != old[FNR]) c++
        }
        END {
            if (extra || FNR != n) { print -1; exit }
            print c + 0
        }' "$1" "$2"
}

# --- compiler-seed-pr.sh --stamp-doc (live SKILL.md, README.md, and directory guards) ---------
cp "$root/README.md" "$work/readme-in.md" || exit 2
run_ok "compiler-seed-pr.sh --stamp-doc readme works directly without GH_TOKEN" env -u GH_TOKEN bash "$seed_pr" --stamp-doc readme 9.8.7 "$work/readme-in.md" "$work/readme-direct.md"
assert_ok "readme is copied unchanged" cmp -s "$work/readme-in.md" "$work/readme-direct.md"

cp "$root/skills/blood/SKILL.md" "$work/skill-in.md" || exit 2
run_ok "compiler-seed-pr.sh --stamp-doc skill works directly without GH_TOKEN" env -u GH_TOKEN bash "$seed_pr" --stamp-doc skill 9.8.7 "$work/skill-in.md" "$work/skill-out.md"
assert_ok "skill snapshot line is rewritten" grep -qF 'The `v9.8.7` snapshot matches the syntax below.' "$work/skill-out.md"
assert_ok "skill ver= line is rewritten" grep -qxF '  ver=9.8.7' "$work/skill-out.md"
assert_ok "skill non-pinned v0.0.17+ line is untouched" grep -qF '(`v0.0.17`+)' "$work/skill-out.md"
assert_ok "skill every ver= line equals 9.8.7" install_versions_ok "$work/skill-out.md" 9.8.7
assert_ok "skill seed-pin notes match 9.8.7" seed_pin_ok "$work/skill-out.md" 9.8.7
assert_ok "skill names v9.8.7" grep -qF '`v9.8.7`' "$work/skill-out.md"
assert_ok "skill only the two pinned lines changed" test "$(changed_lines "$work/skill-in.md" "$work/skill-out.md")" = 2
assert_ok "skill trailing newline is preserved" ends_with_newline "$work/skill-out.md"

mkdir -p "$work/stamp-out-dir" || exit 2
run_bad "compiler-seed-pr.sh --stamp-doc rejects an existing directory path as out" bash "$seed_pr" --stamp-doc readme 9.8.7 "$work/readme-in.md" "$work/stamp-out-dir"
run_bad "compiler-seed-pr.sh --stamp-doc rejects a trailing-slash path as out" bash "$seed_pr" --stamp-doc readme 9.8.7 "$work/readme-in.md" "$work/seed-trail/"

# --- 16. release metadata parity (.github/release/lib.sh) ------------------------------------
if command -v jq >/dev/null 2>&1; then
    run_ok "release metadata parity passes on live repo (--allow-older-seed)" \
        bash -c '. "$1" && check_release_metadata_parity --allow-older-seed --root "$2" --skill "$2/skills/blood/SKILL.md"' \
        _ "$rel_lib" "$root"

    p_root=$work/parity-root
    mkdir -p "$p_root/compiler/ir" "$p_root/.github/release" "$p_root/skills/blood" "$p_root/releases" "$p_root/staged" || exit 2
    cp "$rel_lib" "$rel_plan" "$p_root/.github/release/" || exit 2
    p_sha=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef
    write_p_ver() {
        printf 'pub const BLOOD_VERSION_MAJOR: u16 = %su16\npub const BLOOD_VERSION_MINOR: u16 = %su16\npub const BLOOD_VERSION_PATCH: u16 = %su16\n' \
            "$1" "$2" "$3" > "$p_root/compiler/ir/version.blood" || exit 2
    }
    write_p_seed() {
        printf '{"tag":"v%s","sha256":{"linux-x86_64":"%s","macos-arm64":"%s"}}\n' \
            "$1" "$p_sha" "$p_sha" > "$p_root/.github/release/seed.json" || exit 2
    }
    write_p_skill() {
        printf 'The `v%s` snapshot matches the syntax below.\n  ver=%s\n' "$2" "$2" > "$1" || exit 2
    }
    write_p_ver 0 0 20
    write_p_seed 0.0.20
    write_p_skill "$p_root/skills/blood/SKILL.md" 0.0.20
    write_p_skill "$p_root/staged/SKILL.md" 0.0.20
    printf '# Release v0.0.20\n\nNotes.\n' > "$p_root/releases/v0.0.20.md" || exit 2
    printf '# Release v0.0.19\n\nNotes.\n' > "$p_root/releases/v0.0.19.md" || exit 2
    git init -q "$p_root" || exit 2
    git -C "$p_root" add .github compiler skills releases || exit 2
    git -C "$p_root" -c user.name=Test -c user.email=test@example.invalid -c commit.gpgsign=false commit -q -m 'parity fixture' || exit 2

    run_ok "semver_cmp orders equal, multi-digit, and >64-bit versions without overflow" \
        bash -c '. "$1" && [ "$(semver_cmp 0.0.9 0.0.10)" = -1 ] && [ "$(semver_cmp 0.10.0 0.2.0)" = 1 ] && [ "$(semver_cmp 1.2.3 1.2.3)" = 0 ] && [ "$(semver_cmp 18446744073709551616.0.0 0.0.0)" = 1 ] && [ "$(semver_cmp 0.0.0 18446744073709551616.0.0)" = -1 ] && [ "$(semver_cmp 99999999999999999999.0.1 99999999999999999999.0.2)" = -1 ]' \
        _ "$rel_lib"

    p_crlf=$work/parity-crlf
    mkdir -p "$p_crlf/compiler/ir" || exit 2
    printf 'pub const BLOOD_VERSION_MAJOR: u16 = 0u16\r\npub const BLOOD_VERSION_MINOR: u16 = 0u16\r\npub const BLOOD_VERSION_PATCH: u16 = 20u16\r\n' \
        > "$p_crlf/compiler/ir/version.blood" || exit 2
    run_ok "compiler_version reads CRLF version.blood" \
        bash -c '. "$1" && [ "$(compiler_version "$2")" = "0.0.20" ]' _ "$rel_lib" "$p_crlf"

    run_ok "strict parity passes when version, seed, skill, staged skill, and notes agree" \
        bash -c '. "$1" && check_release_metadata_parity --root "$2" --skill "$2/skills/blood/SKILL.md" --staged-skill "$2/staged/SKILL.md" --notes "$2/releases/v0.0.20.md"' \
        _ "$rel_lib" "$p_root"

    write_p_seed 0.0.19
    write_p_skill "$p_root/skills/blood/SKILL.md" 0.0.19
    run_bad "strict parity rejects older seed (0.0.19 < 0.0.20)" \
        bash -c '. "$1" && check_release_metadata_parity --root "$2" --skill "$2/skills/blood/SKILL.md"' \
        _ "$rel_lib" "$p_root"
    assert_ok "strict older-seed error names seed tag" grep -q 'v0.0.19' "$last_err"

    run_ok "allow-older-seed passes pre-release bump when repo skill=seed and staged skill=compiler" \
        bash -c '. "$1" && check_release_metadata_parity --allow-older-seed --root "$2" --skill "$2/skills/blood/SKILL.md" --staged-skill "$2/staged/SKILL.md" --notes "$2/releases/v0.0.19.md"' \
        _ "$rel_lib" "$p_root"

    write_p_skill "$p_root/staged/SKILL.md" 0.0.19
    run_bad "allow-older-seed rejects stale staged SKILL.md (0.0.19 != 0.0.20)" \
        bash -c '. "$1" && check_release_metadata_parity --allow-older-seed --root "$2" --staged-skill "$2/staged/SKILL.md"' \
        _ "$rel_lib" "$p_root"
    assert_ok "stale staged skill error names ver=0.0.20" grep -q 'ver=0.0.20' "$last_err"
    write_p_skill "$p_root/staged/SKILL.md" 0.0.20

    write_p_seed 0.0.21
    run_bad "allow-older-seed rejects seed newer than compiler (0.0.21 > 0.0.20)" \
        bash -c '. "$1" && check_release_metadata_parity --allow-older-seed --root "$2"' \
        _ "$rel_lib" "$p_root"
    assert_ok "newer-seed error names newer than compiler" grep -q 'newer than compiler' "$last_err"

    write_p_seed 0.0.20
    run_bad "parity rejects stale repo SKILL.md ver=0.0.19 against seed v0.0.20" \
        bash -c '. "$1" && check_release_metadata_parity --root "$2" --skill "$2/skills/blood/SKILL.md"' \
        _ "$rel_lib" "$p_root"

    printf 'The `v0.0.20` snapshot matches.\n  ver=0.0.20\n  ver=0.0.19\n' > "$p_root/skills/blood/SKILL.md" || exit 2
    run_bad "parity rejects mixed ver= lines in SKILL.md" \
        bash -c '. "$1" && check_release_metadata_parity --root "$2" --skill "$2/skills/blood/SKILL.md"' \
        _ "$rel_lib" "$p_root"

    printf 'The `v0.0.19` snapshot matches.\n  ver=0.0.20\n' > "$p_root/skills/blood/SKILL.md" || exit 2
    run_bad "parity rejects SKILL.md missing backticked vX.Y.Z reference" \
        bash -c '. "$1" && check_release_metadata_parity --root "$2" --skill "$2/skills/blood/SKILL.md"' \
        _ "$rel_lib" "$p_root"

    printf 'The `v0.0.20` snapshot matches.\n  ver=0.0.20' > "$p_root/skills/blood/SKILL.md" || exit 2
    run_ok "parity accepts SKILL.md with ver= on final line without trailing newline" \
        bash -c '. "$1" && check_release_metadata_parity --root "$2" --skill "$2/skills/blood/SKILL.md"' \
        _ "$rel_lib" "$p_root"

    write_p_skill "$p_root/skills/blood/SKILL.md" 0.0.20
    ln -s "$p_root/.github/release/seed.json" "$work/seed-link.json" || exit 2
    run_bad "parity rejects symlinked seed.json" \
        bash -c '. "$1" && check_release_metadata_parity --root "$2" --seed "$3"' \
        _ "$rel_lib" "$p_root" "$work/seed-link.json"

    run_bad "parity rejects missing archived release notes" \
        bash -c '. "$1" && check_release_metadata_parity --root "$2" --notes "$2/releases/v9.9.9.md"' \
        _ "$rel_lib" "$p_root"
    printf '   \n\t\n' > "$work/empty-notes.md" || exit 2
    run_bad "parity rejects whitespace-only archived release notes" \
        bash -c '. "$1" && check_release_metadata_parity --root "$2" --notes "$3"' \
        _ "$rel_lib" "$p_root" "$work/empty-notes.md"
    printf 'notes\000here\n' > "$work/nul-notes.md" || exit 2
    run_bad "parity rejects NUL bytes in archived release notes" \
        bash -c '. "$1" && check_release_metadata_parity --root "$2" --notes "$3"' \
        _ "$rel_lib" "$p_root" "$work/nul-notes.md"
    ln -s "$p_root/releases/v0.0.20.md" "$work/notes-link.md" || exit 2
    run_bad "parity rejects symlinked archived release notes" \
        bash -c '. "$1" && check_release_metadata_parity --root "$2" --notes "$3"' \
        _ "$rel_lib" "$p_root" "$work/notes-link.md"

    run_bad "parity fails closed inside if-condition when compiler_version fails" \
        bash -c '. "$1"; if check_release_metadata_parity --root "$2" --seed "$3"; then exit 0; else exit 1; fi' \
        _ "$rel_lib" "$work/no-such-parity-root" "$p_root/.github/release/seed.json"
    assert_ok "if-condition compiler_version error names missing version.blood" grep -q 'compiler/ir/version.blood' "$last_err"
    run_bad "parity fails closed inside if-condition when semver_cmp fails" \
        bash -c '. "$1"; semver_cmp() { echo "::error::forced semver_cmp failure" >&2; return 1; }; if check_release_metadata_parity --root "$2"; then exit 0; else exit 1; fi' \
        _ "$rel_lib" "$p_root"
    assert_ok "if-condition semver_cmp error names forced failure" grep -q 'forced semver_cmp failure' "$last_err"

    p_dash_dir=$work/parity-dash
    mkdir -p "$p_dash_dir" || exit 2
    write_p_skill "$p_dash_dir/-skill.md" 0.0.20
    printf '# Release v0.0.20\n\nNotes.\n' > "$p_dash_dir/-notes.md" || exit 2
    run_ok "parity handles dash-prefixed skill and notes filenames" \
        bash -c 'cd "$1" && . "$2" && check_release_metadata_parity --root "$3" --skill "-skill.md" --notes "-notes.md"' \
        _ "$p_dash_dir" "$rel_lib" "$p_root"
    printf 'bad\000notes\n' > "$p_dash_dir/-nul-notes.md" || exit 2
    run_bad "parity rejects NUL bytes in dash-prefixed notes filename" \
        bash -c 'cd "$1" && . "$2" && check_release_metadata_parity --root "$3" --notes "-nul-notes.md"' \
        _ "$p_dash_dir" "$rel_lib" "$p_root"

    run_plan_env() {
        env -u GITHUB_SHA -u GH_TOKEN -u GITHUB_OUTPUT -u GITHUB_STEP_SUMMARY \
            -u INITIAL_RELEASE -u EVENT_REPO_PRIVATE -u INPUT_PUBLISH -u INPUT_TAG \
            -u INPUT_RELEASE_SHA -u GITHUB_REF -u INPUT_OPEN_SEED_PR \
            -u INPUT_INCLUDE_LINUX_ARM64 -u INPUT_INCLUDE_WINDOWS \
            "$@" bash "$p_root/.github/release/compiler-plan.sh"
    }

    run_ok "compiler-plan.sh passes offline on matching public anomalyco/blood fixture" \
        run_plan_env GITHUB_EVENT_NAME=workflow_dispatch GITHUB_REPOSITORY=anomalyco/blood EVENT_REPO_PRIVATE=false
    rm -f "$p_root/releases/v0.0.20.md"
    run_bad "compiler-plan.sh rejects missing archived release notes on anomalyco/blood" \
        run_plan_env GITHUB_EVENT_NAME=workflow_dispatch GITHUB_REPOSITORY=anomalyco/blood EVENT_REPO_PRIVATE=false
    run_ok "compiler-plan.sh skips public archived-notes check when INITIAL_RELEASE=true" \
        run_plan_env GITHUB_EVENT_NAME=workflow_dispatch GITHUB_REPOSITORY=anomalyco/blood EVENT_REPO_PRIVATE=false INITIAL_RELEASE=true
    run_bad "compiler-plan.sh rejects invalid EVENT_REPO_PRIVATE" \
        run_plan_env GITHUB_EVENT_NAME=workflow_dispatch GITHUB_REPOSITORY=example/blood EVENT_REPO_PRIVATE=maybe
    assert_ok "invalid EVENT_REPO_PRIVATE error names EVENT_REPO_PRIVATE" grep -q 'Invalid EVENT_REPO_PRIVATE' "$last_err"
    run_bad "compiler-plan.sh rejects invalid INITIAL_RELEASE" \
        run_plan_env GITHUB_EVENT_NAME=workflow_dispatch GITHUB_REPOSITORY=example/blood INITIAL_RELEASE=1
    assert_ok "invalid INITIAL_RELEASE error names INITIAL_RELEASE" grep -q 'Invalid INITIAL_RELEASE' "$last_err"
    run_bad "compiler-plan.sh rejects INITIAL_RELEASE=true with publish=true" \
        run_plan_env GITHUB_EVENT_NAME=workflow_dispatch GITHUB_REPOSITORY=example/blood INITIAL_RELEASE=true INPUT_PUBLISH=true
    assert_ok "INITIAL_RELEASE+publish error names INITIAL_RELEASE=true" grep -q 'INITIAL_RELEASE=true is only valid when publish=false' "$last_err"
    run_bad "compiler-plan.sh rejects publish=true open_seed_pr=true include_windows=false" \
        run_plan_env GITHUB_EVENT_NAME=workflow_dispatch GITHUB_REPOSITORY=example/blood INPUT_PUBLISH=true INPUT_OPEN_SEED_PR=true INPUT_INCLUDE_WINDOWS=false
    assert_ok "include_windows=false error names open_seed_pr=true" grep -q 'open_seed_pr=true requires include_windows=true' "$last_err"
    run_ok "compiler-plan.sh passes offline when publish=false and include_windows=false" \
        run_plan_env GITHUB_EVENT_NAME=workflow_dispatch GITHUB_REPOSITORY=example/blood INPUT_PUBLISH=false INPUT_INCLUDE_WINDOWS=false
    run_bad "compiler-plan.sh allows publish=true open_seed_pr=false include_windows=false past guard" \
        run_plan_env GITHUB_EVENT_NAME=workflow_dispatch GITHUB_REPOSITORY=example/blood INPUT_PUBLISH=true INPUT_OPEN_SEED_PR=false INPUT_INCLUDE_WINDOWS=false
    assert_ok "open_seed_pr=false+include_windows=false reaches GH_TOKEN check" grep -q 'GH_TOKEN is required when publish=true' "$last_err"

    seed_z64=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
    run_seed_pr_env() {
        env -u WINDOWS_SHA256 -u LINUX_ARM64_SHA256 -u RUN_URL \
            GH_REPO=example/blood GITHUB_REF=refs/heads/dev VERSION=0.0.20 TAG=v0.0.20 \
            LINUX_SHA256="$seed_z64" INCLUDE_LINUX_ARM64=false MACOS_SHA256="$seed_z64" \
            RELEASE_BODY_SHA256="$seed_z64" GH_TOKEN=offline-test-token \
            "$@" bash "$seed_pr"
    }
    run_bad "compiler-seed-pr.sh rejects missing WINDOWS_SHA256" run_seed_pr_env
    assert_ok "missing WINDOWS_SHA256 error names WINDOWS_SHA256" grep -q 'WINDOWS_SHA256 is required' "$last_err"
    run_bad "compiler-seed-pr.sh rejects invalid WINDOWS_SHA256" run_seed_pr_env WINDOWS_SHA256=not-a-sha256
    assert_ok "invalid WINDOWS_SHA256 error names WINDOWS_SHA256" grep -q 'Invalid WINDOWS_SHA256' "$last_err"

    for opt in --root --version --seed --skill --staged-skill --notes; do
        run_bad "parity rejects explicit empty value for $opt" \
            bash -c '. "$1" && check_release_metadata_parity --root "$2" "$3" ""' \
            _ "$rel_lib" "$p_root" "$opt"
    done

    write_p_skill "$p_root/skills/blood/SKILL.md" 0.0.19
    run_bad "compiler-plan.sh rejects stale SKILL.md offline" \
        run_plan_env GITHUB_EVENT_NAME=workflow_dispatch GITHUB_REPOSITORY=example/blood

    write_p_skill "$p_root/skills/blood/SKILL.md" 0.0.20
    printf '# Release v0.0.20\n\nNotes.\n' > "$work/archived-v0.0.20.md" || exit 2
    p_head_sha=$(git -C "$p_root" rev-parse HEAD) || exit 2
    p_anc_sha=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
    p_gh_bin=$work/parity-gh-bin
    mkdir -p "$p_gh_bin" || exit 2
    cat <<'EOF_GH' > "$p_gh_bin/gh"
#!/bin/sh
set -eu
endpoint=""
for a in "$@"; do
    case "$a" in
        repos/*) endpoint=$a ;;
    esac
done
emit_blob() {
    sha=$1
    file=$2
    b64=$(base64 < "$file" | tr -d '\n')
    sz=$(wc -c < "$file" | tr -d '[:space:]')
    printf '{"sha":"%s","encoding":"base64","size":%s,"content":"%s"}\n' "$sha" "$sz" "$b64"
}
case "$endpoint" in
    */compare/*)
        printf '{"status":"ahead","behind_by":0,"merge_base_commit":{"sha":"%s"}}\n' "$STUB_ANC_SHA"
        ;;
    */git/trees/*)
        tsha=${endpoint##*/git/trees/}
        if [ -n "${STUB_TREE_FAIL_SHA:-}" ] && [ "$tsha" = "$STUB_TREE_FAIL_SHA" ]; then
            printf '%s\n' "${STUB_TREE_FAIL_MSG:-gh: HTTP 500 Internal Server Error}" >&2
            exit 1
        fi
        case "$tsha" in
            "$STUB_ANC_SHA")
                printf '{"sha":"%s","truncated":false,"tree":[' "$tsha"
                printf '{"path":"compiler","mode":"040000","type":"tree","sha":"1111111111111111111111111111111111111111"},'
                printf '{"path":".github","mode":"040000","type":"tree","sha":"2222222222222222222222222222222222222222"},'
                printf '{"path":"skills","mode":"%s","type":"%s","sha":"3333333333333333333333333333333333333333"},' \
                    "${STUB_SKILLS_MODE:-040000}" "${STUB_SKILLS_TYPE:-tree}"
                printf '{"path":"releases","mode":"%s","type":"%s","sha":"4444444444444444444444444444444444444444"}' \
                    "${STUB_RELEASES_MODE:-040000}" "${STUB_RELEASES_TYPE:-tree}"
                printf ']}\n'
                ;;
            1111111111111111111111111111111111111111)
                printf '{"sha":"%s","truncated":false,"tree":[{"path":"ir","mode":"040000","type":"tree","sha":"1111111111111111111111111111111111111112"}]}\n' "$tsha"
                ;;
            1111111111111111111111111111111111111112)
                printf '{"sha":"%s","truncated":false,"tree":[{"path":"version.blood","mode":"100644","type":"blob","sha":"b111111111111111111111111111111111111111"}]}\n' "$tsha"
                ;;
            2222222222222222222222222222222222222222)
                printf '{"sha":"%s","truncated":false,"tree":[{"path":"release","mode":"040000","type":"tree","sha":"2222222222222222222222222222222222222223"}]}\n' "$tsha"
                ;;
            2222222222222222222222222222222222222223)
                printf '{"sha":"%s","truncated":false,"tree":[{"path":"seed.json","mode":"100644","type":"blob","sha":"b222222222222222222222222222222222222221"},{"path":"lib.sh","mode":"100644","type":"blob","sha":"b222222222222222222222222222222222222222"}]}\n' "$tsha"
                ;;
            3333333333333333333333333333333333333333)
                printf '{"sha":"%s","truncated":false,"tree":[{"path":"blood","mode":"%s","type":"%s","sha":"3333333333333333333333333333333333333334"}]}\n' \
                    "$tsha" "${STUB_BLOOD_DIR_MODE:-040000}" "${STUB_BLOOD_DIR_TYPE:-tree}"
                ;;
            3333333333333333333333333333333333333334)
                printf '{"sha":"%s","truncated":false,"tree":[{"path":"SKILL.md","mode":"%s","type":"%s","sha":"b333333333333333333333333333333333333331"}]}\n' \
                    "$tsha" "${STUB_SKILL_MODE:-100644}" "${STUB_SKILL_TYPE:-blob}"
                ;;
            4444444444444444444444444444444444444444)
                if [ "${STUB_HAS_ARCHIVED:-true}" = true ]; then
                    printf '{"sha":"%s","truncated":false,"tree":[{"path":"v0.0.20.md","mode":"%s","type":"%s","sha":"b444444444444444444444444444444444444441"}]}\n' \
                        "$tsha" "${STUB_ARCHIVED_MODE:-100644}" "${STUB_ARCHIVED_TYPE:-blob}"
                else
                    printf '{"sha":"%s","truncated":false,"tree":[]}\n' "$tsha"
                fi
                ;;
            *)
                printf 'unexpected tree sha: %s\n' "$tsha" >&2
                exit 1
                ;;
        esac
        ;;
    */git/blobs/*)
        bsha=${endpoint##*/git/blobs/}
        case "$bsha" in
            b111111111111111111111111111111111111111) emit_blob "$bsha" "$STUB_ROOT/compiler/ir/version.blood" ;;
            b222222222222222222222222222222222222221) emit_blob "$bsha" "$STUB_ROOT/.github/release/seed.json" ;;
            b222222222222222222222222222222222222222) emit_blob "$bsha" "$STUB_LIB_FILE" ;;
            b333333333333333333333333333333333333331) emit_blob "$bsha" "$STUB_ROOT/skills/blood/SKILL.md" ;;
            b444444444444444444444444444444444444441) emit_blob "$bsha" "$STUB_ARCHIVED_FILE" ;;
            *)
                printf 'unexpected blob sha: %s\n' "$bsha" >&2
                exit 1
                ;;
        esac
        ;;
    */releases*)
        if [ -n "${STUB_RELEASES_FAIL:-}" ]; then
            printf '%s\n' "$STUB_RELEASES_FAIL" >&2
            exit 1
        fi
        printf '%s\n' "${STUB_RELEASES_JSON:-[]}"
        ;;
    *)
        printf 'unexpected gh api endpoint: %s\n' "$endpoint" >&2
        exit 1
        ;;
esac
EOF_GH
    chmod +x "$p_gh_bin/gh" || exit 2
    printf '# old lib without parity helper\ncompiler_version() { echo 0.0.20; }\n' > "$work/old-lib.sh" || exit 2
    run_bad "compiler-plan.sh rejects ancestor release_sha lacking check_release_metadata_parity" \
        run_plan_env \
        PATH="$p_gh_bin:$PATH" GH_TOKEN=stub-token \
        GITHUB_EVENT_NAME=workflow_dispatch GITHUB_REPOSITORY=example/blood \
        GITHUB_SHA="$p_head_sha" INPUT_RELEASE_SHA="$p_anc_sha" \
        STUB_ANC_SHA="$p_anc_sha" STUB_ROOT="$p_root" STUB_LIB_FILE="$work/old-lib.sh" \
        STUB_ARCHIVED_FILE="$work/archived-v0.0.20.md"
    assert_ok "incompatible ancestor error names check_release_metadata_parity" grep -q 'check_release_metadata_parity' "$last_err"
    run_ok "compiler-plan.sh accepts compatible ancestor release_sha" \
        run_plan_env \
        PATH="$p_gh_bin:$PATH" GH_TOKEN=stub-token \
        GITHUB_EVENT_NAME=workflow_dispatch GITHUB_REPOSITORY=example/blood \
        GITHUB_SHA="$p_head_sha" INPUT_RELEASE_SHA="$p_anc_sha" \
        STUB_ANC_SHA="$p_anc_sha" STUB_ROOT="$p_root" STUB_LIB_FILE="$rel_lib" \
        STUB_ARCHIVED_FILE="$work/archived-v0.0.20.md"

    run_bad "compiler-plan.sh rejects ancestor-symlink (mode 120000) in remote release_sha" \
        run_plan_env \
        PATH="$p_gh_bin:$PATH" GH_TOKEN=stub-token \
        GITHUB_EVENT_NAME=workflow_dispatch GITHUB_REPOSITORY=example/blood \
        GITHUB_SHA="$p_head_sha" INPUT_RELEASE_SHA="$p_anc_sha" \
        STUB_ANC_SHA="$p_anc_sha" STUB_ROOT="$p_root" STUB_LIB_FILE="$rel_lib" \
        STUB_ARCHIVED_FILE="$work/archived-v0.0.20.md" \
        STUB_BLOOD_DIR_MODE=120000 STUB_BLOOD_DIR_TYPE=blob
    assert_ok "ancestor-symlink error reports non-directory mode 120000" grep -q 'not a directory (mode=120000' "$last_err"

    run_bad "compiler-plan.sh rejects leaf-symlink (mode 120000) in remote release_sha" \
        run_plan_env \
        PATH="$p_gh_bin:$PATH" GH_TOKEN=stub-token \
        GITHUB_EVENT_NAME=workflow_dispatch GITHUB_REPOSITORY=example/blood \
        GITHUB_SHA="$p_head_sha" INPUT_RELEASE_SHA="$p_anc_sha" \
        STUB_ANC_SHA="$p_anc_sha" STUB_ROOT="$p_root" STUB_LIB_FILE="$rel_lib" \
        STUB_ARCHIVED_FILE="$work/archived-v0.0.20.md" \
        STUB_SKILL_MODE=120000 STUB_SKILL_TYPE=blob
    assert_ok "leaf-symlink error reports non-regular mode 120000" grep -q 'not a regular file (mode=120000' "$last_err"

    run_bad "compiler-plan.sh rejects gitlink/submodule leaf (mode 160000) in remote release_sha" \
        run_plan_env \
        PATH="$p_gh_bin:$PATH" GH_TOKEN=stub-token \
        GITHUB_EVENT_NAME=workflow_dispatch GITHUB_REPOSITORY=example/blood \
        GITHUB_SHA="$p_head_sha" INPUT_RELEASE_SHA="$p_anc_sha" \
        STUB_ANC_SHA="$p_anc_sha" STUB_ROOT="$p_root" STUB_LIB_FILE="$rel_lib" \
        STUB_ARCHIVED_FILE="$work/archived-v0.0.20.md" \
        STUB_SKILL_MODE=160000 STUB_SKILL_TYPE=commit
    assert_ok "gitlink leaf error reports non-regular mode 160000" grep -q 'not a regular file (mode=160000' "$last_err"

    run_bad "compiler-plan.sh reports missing archived notes when entry absent in remote tree" \
        run_plan_env \
        PATH="$p_gh_bin:$PATH" GH_TOKEN=stub-token \
        GITHUB_EVENT_NAME=workflow_dispatch GITHUB_REPOSITORY=anomalyco/blood EVENT_REPO_PRIVATE=false \
        GITHUB_SHA="$p_head_sha" INPUT_RELEASE_SHA="$p_anc_sha" \
        STUB_ANC_SHA="$p_anc_sha" STUB_ROOT="$p_root" STUB_LIB_FILE="$rel_lib" \
        STUB_ARCHIVED_FILE="$work/archived-v0.0.20.md" \
        STUB_HAS_ARCHIVED=false
    assert_ok "absent archived notes error reports Missing archived release notes" grep -q 'Missing archived release notes releases/v0.0.20.md' "$last_err"

    run_bad "compiler-plan.sh distinguishes HTTP 500 API failure from missing archived notes" \
        run_plan_env \
        PATH="$p_gh_bin:$PATH" GH_TOKEN=stub-token \
        GITHUB_EVENT_NAME=workflow_dispatch GITHUB_REPOSITORY=anomalyco/blood EVENT_REPO_PRIVATE=false \
        GITHUB_SHA="$p_head_sha" INPUT_RELEASE_SHA="$p_anc_sha" \
        STUB_ANC_SHA="$p_anc_sha" STUB_ROOT="$p_root" STUB_LIB_FILE="$rel_lib" \
        STUB_ARCHIVED_FILE="$work/archived-v0.0.20.md" \
        STUB_TREE_FAIL_SHA=4444444444444444444444444444444444444444
    assert_ok "HTTP 500 error reports Could not read archived notes with HTTP 500 stderr" grep -q 'Could not read releases/v0.0.20.md.*HTTP 500' "$last_err"

    run_bad "compiler-plan.sh distinguishes HTTP 404 tree error from missing archived notes" \
        run_plan_env \
        PATH="$p_gh_bin:$PATH" GH_TOKEN=stub-token \
        GITHUB_EVENT_NAME=workflow_dispatch GITHUB_REPOSITORY=anomalyco/blood EVENT_REPO_PRIVATE=false \
        GITHUB_SHA="$p_head_sha" INPUT_RELEASE_SHA="$p_anc_sha" \
        STUB_ANC_SHA="$p_anc_sha" STUB_ROOT="$p_root" STUB_LIB_FILE="$rel_lib" \
        STUB_ARCHIVED_FILE="$work/archived-v0.0.20.md" \
        STUB_TREE_FAIL_SHA=4444444444444444444444444444444444444444 \
        STUB_TREE_FAIL_MSG='gh: Not Found (HTTP 404)'
    assert_ok "HTTP 404 tree error reports Could not read archived notes with HTTP 404 stderr" grep -q 'Could not read releases/v0.0.20.md.*HTTP 404' "$last_err"

    # prev_tag resolution: picks highest published non-draft, non-prerelease stable vX.Y.Z < version
    # independently from seed_tag (keeping releases/$seed_tag.md parity), falls back to seed_tag when
    # offline / initial_release / no older stable release exists, and fails closed on API/JSON error.
    printf '# Release v0.0.20\n\nNotes.\n' > "$p_root/releases/v0.0.20.md" || exit 2
    printf 'pub const BLOOD_VERSION_MAJOR: u16 = 0u16\npub const BLOOD_VERSION_MINOR: u16 = 0u16\npub const BLOOD_VERSION_PATCH: u16 = 25u16\n' > "$p_root/compiler/ir/version.blood" || exit 2
    p_out_file=$work/plan-prev-tag.out
    : > "$p_out_file"
    p_rel_pages='[{"tag_name":"v0.0.26","draft":false,"prerelease":false},{"tag_name":"v0.0.25","draft":false,"prerelease":false},{"tag_name":"v0.0.25-dev.20261226.1","draft":false,"prerelease":true},{"tag_name":"v0.0.24","draft":true,"prerelease":false},{"tag_name":"v0.0.23","draft":false,"prerelease":true},{"tag_name":"v0.0.22","draft":false,"prerelease":false}]
[{"tag_name":"v0.0.24","draft":false,"prerelease":false},{"tag_name":"v0.0.9","draft":false,"prerelease":false},{"tag_name":"not-a-tag","draft":false,"prerelease":false}]'
    run_ok "compiler-plan.sh resolves prev_tag to highest published stable release < version across pages" \
        run_plan_env \
        PATH="$p_gh_bin:$PATH" GH_TOKEN=stub-token \
        GITHUB_EVENT_NAME=workflow_dispatch GITHUB_REPOSITORY=anomalyco/blood EVENT_REPO_PRIVATE=false \
        GITHUB_OUTPUT="$p_out_file" STUB_RELEASES_JSON="$p_rel_pages"
    assert_ok "prev_tag output is v0.0.24 (not seed v0.0.20)" grep -qx 'prev_tag=v0.0.24' "$p_out_file"
    assert_ok "plan output reports seed_tag=v0.0.20 and prev_tag=v0.0.24" grep -q 'seed_tag=v0.0.20 prev_tag=v0.0.24' "$last_out"

    : > "$p_out_file"
    run_ok "compiler-plan.sh falls back to seed_tag when offline (no GH_TOKEN)" \
        run_plan_env \
        PATH="$p_gh_bin:$PATH" \
        GITHUB_EVENT_NAME=workflow_dispatch GITHUB_REPOSITORY=anomalyco/blood EVENT_REPO_PRIVATE=false \
        GITHUB_OUTPUT="$p_out_file" STUB_RELEASES_FAIL="must not be called offline"
    assert_ok "offline prev_tag falls back to seed v0.0.20" grep -qx 'prev_tag=v0.0.20' "$p_out_file"

    : > "$p_out_file"
    run_ok "compiler-plan.sh skips releases query when INITIAL_RELEASE=true" \
        run_plan_env \
        PATH="$p_gh_bin:$PATH" GH_TOKEN=stub-token \
        GITHUB_EVENT_NAME=workflow_dispatch GITHUB_REPOSITORY=anomalyco/blood EVENT_REPO_PRIVATE=false \
        INITIAL_RELEASE=true GITHUB_OUTPUT="$p_out_file" STUB_RELEASES_FAIL="must not be called on initial_release"
    assert_ok "initial_release prev_tag falls back to seed v0.0.20" grep -qx 'prev_tag=v0.0.20' "$p_out_file"

    : > "$p_out_file"
    run_ok "compiler-plan.sh falls back to seed_tag when no published stable release < version exists" \
        run_plan_env \
        PATH="$p_gh_bin:$PATH" GH_TOKEN=stub-token \
        GITHUB_EVENT_NAME=workflow_dispatch GITHUB_REPOSITORY=anomalyco/blood EVENT_REPO_PRIVATE=false \
        GITHUB_OUTPUT="$p_out_file" STUB_RELEASES_JSON='[{"tag_name":"v0.0.25","draft":false,"prerelease":false},{"tag_name":"v0.0.24","draft":true,"prerelease":false}]'
    assert_ok "no-older-stable prev_tag falls back to seed v0.0.20" grep -qx 'prev_tag=v0.0.20' "$p_out_file"

    run_bad "compiler-plan.sh fails closed when releases API errors with GH_TOKEN set" \
        run_plan_env \
        PATH="$p_gh_bin:$PATH" GH_TOKEN=stub-token \
        GITHUB_EVENT_NAME=workflow_dispatch GITHUB_REPOSITORY=anomalyco/blood EVENT_REPO_PRIVATE=false \
        STUB_RELEASES_FAIL="gh: HTTP 500 Internal Server Error"
    assert_ok "releases API error names HTTP 500" grep -q 'Could not query releases for anomalyco/blood.*HTTP 500' "$last_err"

    run_bad "compiler-plan.sh fails closed on non-array releases JSON payload" \
        run_plan_env \
        PATH="$p_gh_bin:$PATH" GH_TOKEN=stub-token \
        GITHUB_EVENT_NAME=workflow_dispatch GITHUB_REPOSITORY=anomalyco/blood EVENT_REPO_PRIVATE=false \
        STUB_RELEASES_JSON='{"message":"API rate limit exceeded"}'
    assert_ok "malformed releases payload reports parse failure" grep -q 'Could not parse releases response for anomalyco/blood' "$last_err"

    # Release manifest, staging, push, and seed directory validation.
    rv_dir=$work/rel-val
    rv_rel=$root/.github/release
    mkdir -p "$rv_dir/bin" "$rv_dir/out" "$rv_dir/seed-real" "$rv_dir/home" "$rv_dir/cwd" "$rv_dir/bad-rel" || exit 2
    rv_sha2=fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210
    for rv_cmd in git curl gh; do
        printf '#!/bin/sh\n: > "%s/%s.called"\nexit 99\n' "$rv_dir" "$rv_cmd" > "$rv_dir/bin/$rv_cmd" || exit 2
        chmod +x "$rv_dir/bin/$rv_cmd" || exit 2
    done
    rv_path=$rv_dir/bin:$PATH

    jq -n --arg s "$p_sha" '{
        release: {
            version: "1.2.3",
            targets: {
                "linux-x64": {url: "/release/bgrep/files/bgrep-1.2.3-linux-x64.tar.gz", sha256: $s},
                "linux-arm64": {url: "/release/bgrep/files/bgrep-1.2.3-linux-arm64.tar.gz", sha256: $s},
                "macos-arm64": {url: "/release/bgrep/files/bgrep-1.2.3-macos-arm64.tar.gz", sha256: $s}
            }
        }
    }' > "$rv_dir/good.json" || exit 2
    run_ok "stage-aur renders valid manifest" \
        env PATH="$rv_path" bash "$rv_rel/stage-aur.sh" --render-only --manifest "$rv_dir/good.json" bgrep 1.2.3 "$rv_dir/out/aur"
    run_ok "stage-homebrew renders valid manifest" \
        env PATH="$rv_path" bash "$rv_rel/stage-homebrew.sh" --manifest "$rv_dir/good.json" bgrep 1.2.3 "$rv_dir/out/brew"
    run_ok "stage-aur renders tool with depends array" \
        env PATH="$rv_path" bash "$rv_rel/stage-aur.sh" --render-only --manifest "$rv_dir/good.json" blood-tools 1.2.3 "$rv_dir/out/aur-deps"
    run_ok "stage-homebrew renders tool with depends array" \
        env PATH="$rv_path" bash "$rv_rel/stage-homebrew.sh" --manifest "$rv_dir/good.json" blood-tools 1.2.3 "$rv_dir/out/brew-deps"

    jq '.release.targets["linux-arm64"].url = "/a b"' "$rv_dir/good.json" > "$rv_dir/bad-url.json" || exit 2
    jq '.release.targets["linux-x64"].sha256 = "not-a-sha256"' "$rv_dir/good.json" > "$rv_dir/bad-sha.json" || exit 2
    { cat "$rv_dir/good.json"; printf '{}\n'; } > "$rv_dir/multi.json" || exit 2
    jq '.release.version = "1.2\u0000.3"' "$rv_dir/good.json" > "$rv_dir/nul-ver.json" || exit 2
    jq '.release.targets["linux-x64"].url = "/a\u0000b"' "$rv_dir/good.json" > "$rv_dir/nul-url.json" || exit 2
    jq '.release.targets["linux-x64"].sha256 = "000000000000000000000000000000000000000000000000000000000000000\u00000"' "$rv_dir/good.json" > "$rv_dir/nul-sha.json" || exit 2
    jq '.release.targets["linux-arm64"] = "bad"' "$rv_dir/good.json" > "$rv_dir/bad-target.json" || exit 2
    for rv_case in bad-url bad-sha multi nul-ver nul-url nul-sha bad-target; do
        run_bad "stage-aur rejects $rv_case manifest" \
            env PATH="$rv_path" bash "$rv_rel/stage-aur.sh" --render-only --manifest "$rv_dir/$rv_case.json" bgrep 1.2.3 "$rv_dir/out/aur-$rv_case"
        run_bad "stage-homebrew rejects $rv_case manifest" \
            env PATH="$rv_path" bash "$rv_rel/stage-homebrew.sh" --manifest "$rv_dir/$rv_case.json" bgrep 1.2.3 "$rv_dir/out/brew-$rv_case"
    done
    run_bad "stage-aur rejects empty --manifest without fetching" \
        env PATH="$rv_path" bash "$rv_rel/stage-aur.sh" --render-only --manifest "" bgrep 1.2.3 "$rv_dir/out/aur-empty"
    run_bad "stage-homebrew rejects empty --manifest without fetching" \
        env PATH="$rv_path" bash "$rv_rel/stage-homebrew.sh" --manifest "" bgrep 1.2.3 "$rv_dir/out/brew-empty"
    assert_false "stage-aur/stage-homebrew made no curl call" test -e "$rv_dir/curl.called"

    # Non-ASCII characters must not match ASCII ranges under UTF-8 locales (LC_ALL unset).
    rv_utf8=$(locale -a 2>/dev/null | grep -iE '^en_US\.utf-?8$' | head -n 1 || true)
    if [ -n "$rv_utf8" ]; then
        run_ok "lib.sh validators and publish.sh reject non-ASCII under $rv_utf8" \
            env -u LC_ALL -u LC_COLLATE -u LC_CTYPE LANG="$rv_utf8" bash -c '
                . "$1/lib.sh"
                e=$'\''\xc3\xa9'\''
                half=$'\''\xc2\xbd'\''
                if is_sha256 "000000000000000000000000000000000000000000000000000000000000000${e}"; then exit 1; fi
                if is_git_sha "000000000000000000000000000000000000000${e}"; then exit 1; fi
                if is_semver "1.${half}.0"; then exit 1; fi
                if is_channel "d${e}v"; then exit 1; fi
                is_channel "stable"
                err=$(bash "$1/publish.sh" bgrep 1.2.3 "d${e}v" "$2" 2>&1) && exit 1
                case "$err" in *"Invalid channel"*) ;; *) exit 1 ;; esac
            ' _ "$rv_rel" "$rv_dir"
    else
        printf 'skip  release validator UTF-8 locale check (en_US.UTF-8 not installed)\n'
    fi

    # Invalid tools.json depends must fail closed instead of being dropped.
    cp "$rv_rel/lib.sh" "$rv_rel/stage-aur.sh" "$rv_rel/stage-homebrew.sh" "$rv_dir/bad-rel/" || exit 2
    for rv_dep in '"bgrep"' '[""]' '["bawk\nbfd"]' '["bawk\u0000bfd"]'; do
        jq -n --argjson d "$rv_dep" '{bgrep: {summary: "s", homepage: "https://example.invalid", depends: $d}}' > "$rv_dir/bad-rel/tools.json" || exit 2
        run_bad "stage-aur rejects invalid depends $rv_dep" \
            env PATH="$rv_path" bash "$rv_dir/bad-rel/stage-aur.sh" --render-only --manifest "$rv_dir/good.json" bgrep 1.2.3 "$rv_dir/out/aur-dep"
        run_bad "stage-homebrew rejects invalid depends $rv_dep" \
            env PATH="$rv_path" bash "$rv_dir/bad-rel/stage-homebrew.sh" --manifest "$rv_dir/good.json" bgrep 1.2.3 "$rv_dir/out/brew-dep"
    done

    # push-aur.sh and push-homebrew.sh reject digest mismatch and symlinks before git clone.
    rv_pkg_sha=$(bash -c '. "$1" && sha256_of "$2"' _ "$rel_lib" "$rv_dir/out/aur/PKGBUILD") || exit 2
    rv_src_sha=$(bash -c '. "$1" && sha256_of "$2"' _ "$rel_lib" "$rv_dir/out/aur/.SRCINFO") || exit 2
    rv_rb_sha=$(bash -c '. "$1" && sha256_of "$2"' _ "$rel_lib" "$rv_dir/out/brew/bgrep.rb") || exit 2
    run_bad "push-aur rejects PKGBUILD digest mismatch" \
        env PATH="$rv_path" AUR_SSH_PRIVATE_KEY=dummy bash "$rv_rel/push-aur.sh" bgrep "$rv_dir/out/aur" 1.2.3 "$rv_sha2" "$rv_src_sha"
    run_bad "push-aur rejects .SRCINFO digest mismatch" \
        env PATH="$rv_path" AUR_SSH_PRIVATE_KEY=dummy bash "$rv_rel/push-aur.sh" bgrep "$rv_dir/out/aur" 1.2.3 "$rv_pkg_sha" "$rv_sha2"
    mkdir -p "$rv_dir/out/aur-sym" "$rv_dir/out/brew-sym" || exit 2
    ln -s "$rv_dir/out/aur/PKGBUILD" "$rv_dir/out/aur-sym/PKGBUILD" || exit 2
    cp "$rv_dir/out/aur/.SRCINFO" "$rv_dir/out/aur-sym/.SRCINFO" || exit 2
    ln -s "$rv_dir/out/aur" "$rv_dir/out/aur-dir-sym" || exit 2
    ln -s "$rv_dir/out/brew/bgrep.rb" "$rv_dir/out/brew-sym/bgrep.rb" || exit 2
    run_bad "push-aur rejects symlinked PKGBUILD" \
        env PATH="$rv_path" AUR_SSH_PRIVATE_KEY=dummy bash "$rv_rel/push-aur.sh" bgrep "$rv_dir/out/aur-sym" 1.2.3 "$rv_pkg_sha" "$rv_src_sha"
    run_bad "push-aur rejects symlinked staged dir" \
        env PATH="$rv_path" AUR_SSH_PRIVATE_KEY=dummy bash "$rv_rel/push-aur.sh" bgrep "$rv_dir/out/aur-dir-sym" 1.2.3 "$rv_pkg_sha" "$rv_src_sha"
    run_bad "push-homebrew rejects formula digest mismatch" \
        env PATH="$rv_path" HOMEBREW_TAP_DEPLOY_KEY=dummy bash "$rv_rel/push-homebrew.sh" bgrep "$rv_dir/out/brew/bgrep.rb" 1.2.3 "$rv_sha2"
    run_bad "push-homebrew rejects symlinked formula" \
        env PATH="$rv_path" HOMEBREW_TAP_DEPLOY_KEY=dummy bash "$rv_rel/push-homebrew.sh" bgrep "$rv_dir/out/brew-sym/bgrep.rb" 1.2.3 "$rv_rb_sha"
    assert_false "push scripts exited before invoking git" test -e "$rv_dir/git.called"

    # seed.sh rejects symlinked BLOOD_SEED_DIR (including trailing /.) and '..' leaf, and ignores relative XDG_CACHE_HOME.
    ln -s "$rv_dir/seed-real" "$rv_dir/seed-link" || exit 2
    run_bad "seed.sh rejects symlinked BLOOD_SEED_DIR" \
        env PATH="$rv_path" BLOOD_SEED_DIR="$rv_dir/seed-link" bash "$rv_rel/seed.sh" linux-x86_64
    run_bad "seed.sh rejects symlinked BLOOD_SEED_DIR with trailing /." \
        env PATH="$rv_path" BLOOD_SEED_DIR="$rv_dir/seed-link/." bash "$rv_rel/seed.sh" linux-x86_64
    run_bad "seed.sh rejects BLOOD_SEED_DIR ending in .." \
        env PATH="$rv_path" BLOOD_SEED_DIR="$rv_dir/seed-real/.." bash "$rv_rel/seed.sh" linux-x86_64
    assert_false "seed.sh rejected invalid dirs before invoking curl" test -e "$rv_dir/curl.called"
    run_bad "seed.sh with relative XDG_CACHE_HOME stops at stub curl" \
        sh -c 'cd "$1" && env -u BLOOD_SEED_DIR -u RUNNER_TEMP -u GH_TOKEN -u GITHUB_TOKEN PATH="$2" XDG_CACHE_HOME=relcache HOME="$3" bash "$4/seed.sh" linux-x86_64' \
        _ "$rv_dir/cwd" "$rv_path" "$rv_dir/home" "$rv_rel"
    assert_false "seed.sh ignored relative XDG_CACHE_HOME" test -e "$rv_dir/cwd/relcache"
    assert_ok "seed.sh fell back to HOME/.cache/blood/seed" test -d "$rv_dir/home/.cache/blood/seed"
else
    printf 'skip  release metadata parity and compiler-plan checks (jq not installed)\n'
fi

# Keep the Windows cold-bootstrap baseline CPU pin and strict release-check gate wired.
if [ ! -f "$win_wf" ]; then
    total=$((total + 1))
    fail=$((fail + 1))
    printf 'FAIL  .github/workflows/windows.yml is absent\n'
else
    if awk '
        /^[[:space:]]*#/ { next }
        /^jobs:[[:space:]]*$/ { in_jobs = 1; job = ""; next }
        /^[^[:space:]]/ { in_jobs = 0; job = ""; in_emit_step = 0; in_emit_env = 0; in_win_env = 0; in_pkg_env = 0 }
        in_jobs && /^  [a-zA-Z0-9_-]+:/ {
            job = $1
            sub(/:$/, "", job)
            in_emit_step = 0
            in_emit_env = 0
            in_win_env = 0
            in_pkg_env = 0
            next
        }
        /(^|[[:space:]])id-token:[[:space:]]*["\047]?write["\047]?([[:space:]]|$)/ {
            if (in_jobs && job == "sign-windows") sign_id_token = 1
            else other_id_token++
        }
        job == "sign-windows" {
            if (/actions\/checkout/ || /\*[a-zA-Z0-9_-]*checkout/) sign_checkout = 1
        }
        job == "cold-bootstrap-emit" {
            if (/^      - name: Stage 1 \(K2\) emits x86_64-pc-windows-msvc LLVM IR/) { in_emit_step = 1; next }
            if (in_emit_step && /^      - /) { in_emit_step = 0; in_emit_env = 0 }
            if (in_emit_step && /^        env:/) { in_emit_env = 1; next }
            if (in_emit_env && /^        [^ ]/) { in_emit_env = 0 }
            if (in_emit_env && /^          BLOOD_CPU:[[:space:]]*["\047]?x86-64["\047]?[[:space:]]*$/) emit_cpu = 1
            if (in_emit_step && /grep/ && /MANIFEST\.txt/) {
                chk = $0
                sub(/\|\|.*$/, "", chk)
                if (chk ~ /-march=x86-64([^a-zA-Z0-9-]|$)/) emit_chk = 1
            }
        }
        job == "cold-bootstrap-windows" {
            if (/^    env:/) { in_win_env = 1; next }
            if (in_win_env && /^    [^ ]/) { in_win_env = 0 }
            if (in_win_env && /^      BLOOD_CPU:[[:space:]]*["\047]?x86-64["\047]?[[:space:]]*$/) win_cpu = 1
        }
        job == "cold-bootstrap-package" {
            if (/^    env:/) { in_pkg_env = 1; next }
            if (in_pkg_env && /^    [^ ]/) { in_pkg_env = 0 }
            if (in_pkg_env && /^      BLOOD_CPU:[[:space:]]*["\047]?x86-64["\047]?[[:space:]]*$/) pkg_cpu = 1
        }
        job == "cold-bootstrap-gate" {
            if (/release-check/ && /--strict([[:space:]]|$)/ && /--name blood([[:space:]]|$)/ && /--target windows-x86_64([[:space:]]|$)/) gate_ok = 1
        }
        END {
            if (emit_cpu && emit_chk && win_cpu && pkg_cpu && gate_ok && sign_id_token && !other_id_token && !sign_checkout) exit 0
            printf "emit_cpu=%d emit_chk=%d win_cpu=%d pkg_cpu=%d gate_ok=%d sign_id_token=%d other_id_token=%d sign_checkout=%d\n", emit_cpu+0, emit_chk+0, win_cpu+0, pkg_cpu+0, gate_ok+0, sign_id_token+0, other_id_token+0, sign_checkout+0 > "/dev/stderr"
            exit 1
        }
    ' "$win_wf" 2>"$work/win-wf.err"; then
        pass "windows.yml cold-bootstrap pins BLOOD_CPU=x86-64, scopes id-token: write to sign-windows, and runs the strict release gate"
    else
        total=$((total + 1))
        fail=$((fail + 1))
        printf 'FAIL  windows.yml cold-bootstrap failed BLOOD_CPU, sign-windows, or strict gate check: %s\n' "$(cat "$work/win-wf.err")"
    fi
fi

# Verify build-linux-compiler-release.sh fails closed (exit 2) when readelf fails on the sysroot probe.
blcr=$here/build-linux-compiler-release.sh
assert_ok "build-linux-compiler-release.sh calls check_sysroot_probe_elf" grep -qx 'check_sysroot_probe_elf' "$blcr"
assert_ok "build-linux-compiler-release.sh calls check_probe_no_relr on probe.so" \
    grep -q '^check_probe_no_relr "\$work/tmp/probe\.so" "sysroot shared-library probe"$' "$blcr"
blcr_dir=$work/blcr-probe
mkdir -p "$blcr_dir/bin" "$blcr_dir/w/tmp" || exit 2
: > "$blcr_dir/w/tmp/probe"
cat > "$blcr_dir/bin/readelf" <<'EOF'
#!/bin/sh
if [ "${STUB_READELF_FAIL:-}" = "$1" ]; then
    exit 1
fi
case $1 in
    -n) printf 'x86-64-v3\n' ;;
    -d) [ "${STUB_READELF_RELR:-0}" = 1 ] && printf ' 0x0000000000000024 (RELR)\n' ;;
    -V) ;;
esac
exit 0
EOF
chmod +x "$blcr_dir/bin/readelf" || exit 2
{
    printf 'set -eu\nwork=$1\ncross=0\nkeep=0\n' &&
    sed -n '/^die() {$/,/^}$/p' "$blcr" &&
    sed -n '/^check_probe_no_relr() {$/,/^}$/p' "$blcr" &&
    sed -n '/^check_sysroot_probe_elf() {$/,/^}$/p' "$blcr" &&
    printf 'check_sysroot_probe_elf\n'
} > "$blcr_dir/run.sh" || exit 2
run_ok "build-linux-compiler-release probe ELF check accepts clean probe" \
    env PATH="$blcr_dir/bin:$PATH" sh "$blcr_dir/run.sh" "$blcr_dir/w"
for flag in -n -d -V; do
    _pr_rc=0
    env PATH="$blcr_dir/bin:$PATH" STUB_READELF_FAIL="$flag" sh "$blcr_dir/run.sh" "$blcr_dir/w" >"$last_out" 2>"$last_err" || _pr_rc=$?
    if [ "$_pr_rc" -eq 2 ] && grep -q "readelf $flag failed on sysroot probe binary" "$last_err"; then
        pass "build-linux-compiler-release fails closed (exit 2) when readelf $flag fails"
    else
        bad "build-linux-compiler-release readelf $flag failure (rc=$_pr_rc, err=$(cat "$last_err"))"
    fi
done
_pr_rc=0
env PATH="$blcr_dir/bin:$PATH" STUB_READELF_RELR=1 sh "$blcr_dir/run.sh" "$blcr_dir/w" >"$last_out" 2>"$last_err" || _pr_rc=$?
if [ "$_pr_rc" -eq 2 ] && grep -q 'sysroot probe binary carries DT_RELR' "$last_err"; then
    pass "build-linux-compiler-release rejects DT_RELR on sysroot probe binary (exit 2)"
else
    bad "build-linux-compiler-release DT_RELR rejection (rc=$_pr_rc, err=$(cat "$last_err"))"
fi

# --- build-linux-compiler-release.sh PGO training jobs, topology and parallel steps ------------
assert_ok "build-linux-compiler-release.sh calls resolve_pgo_train_jobs" \
    grep -q '^resolve_pgo_train_jobs "\$jobs" "\${BLOOD_PGO_TRAIN_JOBS:-}"$' "$blcr"
assert_ok "build-linux-compiler-release.sh calls log_cpu_topology" grep -qx 'log_cpu_topology' "$blcr"
assert_ok "build-linux-compiler-release.sh calls run_pgo_train" grep -qx '    run_pgo_train' "$blcr"
assert_ok "build-linux-compiler-release.sh cleans env before probes and clears inputs before first compile" \
    awk '
        /^reexec_clean_env "\$@"$/ && !re { re = NR }
        /^seed_version=/ && !sv { sv = NR }
        /hb_raw=/ && !hb { hb = NR }
        /^resolve_pgo_train_jobs / && !rp { rp = NR }
        /^tmpbase=/ && !tb { tb = NR }
        /^clear_release_input_env$/ && !cl { cl = NR }
        /^export HOME="\$work\/home" TMPDIR="\$work\/tmp"$/ && !hm { hm = NR }
        /^sh "\$root\/tools\/stage-bootstrap-ws\.sh"/ && !st { st = NR }
        /^compat_obj=/ && !co { co = NR }
        /rt_build_x86_64_v3_isa_note / && !ia { ia = NR }
        /^run_seed_build\(\)/ && !rb { rb = NR }
        END {
            exit !(re > 0 && re < sv && re < hb && rp < cl && tb < cl &&
                   cl < hm && hm < st && hm < co && hm < ia && hm < rb)
        }
    ' "$blcr"
{
    printf 'set -eu\nunset IFS\nLC_ALL=C\nTZ=UTC\nexport LC_ALL TZ\n'
    grep '^release_input_vars=' "$blcr"
    sed -n '/^release_env_is_clean() {$/,/^}$/p' "$blcr"
    sed -n '/^reexec_clean_env() {$/,/^}$/p' "$blcr"
    sed -n '/^clear_release_input_env() {$/,/^}$/p' "$blcr"
    cat <<'SCRUB_EOF'
reexec_clean_env "$@"
[ "$#" -eq 2 ] && [ "$1" = "arg 1" ] && [ "$2" = "arg2" ] || { echo "lost argv" >&2; exit 1; }
for v in BLOOD_TOOLCHAIN_AUTO BLOOD_NATIVE_TARGET BLOOD_LD BLOOD_EMIT_RELOCS \
         BLOOD_THREADS BLOOD_CC BLOOD_VERIFY BLOOD_TOOLCHAIN \
         LLVM_PROFILE_FILE XDG_CACHE_HOME XDG_STATE_HOME CPATH LD_LIBRARY_PATH \
         AWKPATH AWKLIBPATH MULTI MixedCase http_proxy https_proxy all_proxy no_proxy \
         jobs _BLOOD_RELEASE_REEXEC; do
    if eval "[ -n \"\${$v+set}\" ]"; then
        printf 'leaked %s\n' "$v" >&2
        exit 1
    fi
done
if env | grep -q '^a-b='; then
    echo "leaked non-identifier a-b" >&2
    exit 1
fi
[ "${BLOOD_JOBS:-}" = "4" ] || { echo "lost BLOOD_JOBS" >&2; exit 1; }
[ "${BLOOD_PGO_TRAIN_JOBS:-}" = "2" ] || { echo "lost BLOOD_PGO_TRAIN_JOBS" >&2; exit 1; }
[ "${BLOOD_CLANG:-}" = 'clang $(echo bad) * "q"' ] || { echo "lost BLOOD_CLANG" >&2; exit 1; }
[ -n "${BLOOD_META_OUT+set}" ] && [ -z "$BLOOD_META_OUT" ] || { echo "lost empty BLOOD_META_OUT" >&2; exit 1; }
[ -z "${BLOOD_HOST_BLOOD+set}" ] || { echo "invented BLOOD_HOST_BLOOD" >&2; exit 1; }
[ "${SOURCE_DATE_EPOCH:-}" = "123" ] || { echo "lost SOURCE_DATE_EPOCH" >&2; exit 1; }
[ "${TMPDIR:-}" = "/tmp" ] || { echo "lost TMPDIR" >&2; exit 1; }
clear_release_input_env
for v in BLOOD_CLANG BLOOD_RELEASE_LTO BLOOD_RELEASE_PGO BLOOD_RELEASE_PROFDATA \
         BLOOD_RELEASE_PROFDATA_OUT BLOOD_JOBS BLOOD_PGO_TRAIN_JOBS BLOOD_KEEP_WORK \
         BLOOD_PREV_SIGS_DIR BLOOD_REQUIRE_UPGRADE BLOOD_META_OUT \
         BLOOD_AARCH64_RUN_SYSROOT BLOOD_HOST_BLOOD; do
    if eval "[ -n \"\${$v+set}\" ]"; then
        printf 'input remained exported: %s\n' "$v" >&2
        exit 1
    fi
done
[ -n "${PATH:-}" ] && [ "${LC_ALL:-}" = "C" ] && [ "${TZ:-}" = "UTC" ] && [ "${SOURCE_DATE_EPOCH:-}" = "123" ]
SCRUB_EOF
} > "$blcr_dir/scrub.sh" || exit 2
run_ok "reexec_clean_env and clear_release_input_env isolate full env and preserve documented inputs" \
    env -i PATH="$PATH" TMPDIR=/tmp SOURCE_DATE_EPOCH=123 \
    BLOOD_JOBS=4 BLOOD_PGO_TRAIN_JOBS=2 BLOOD_CLANG='clang $(echo bad) * "q"' BLOOD_META_OUT="" \
    BLOOD_TOOLCHAIN_AUTO=1 BLOOD_NATIVE_TARGET=wasm32-wasi BLOOD_LD=/bin/false \
    BLOOD_EMIT_RELOCS=1 BLOOD_THREADS=9 BLOOD_CC=/bin/false BLOOD_VERIFY=1 \
    BLOOD_TOOLCHAIN=0.0.1 LLVM_PROFILE_FILE=/tmp/x XDG_CACHE_HOME=/tmp/x XDG_STATE_HOME=/tmp/x \
    CPATH=/tmp/bad LD_LIBRARY_PATH=/tmp/bad AWKPATH=/tmp/bad AWKLIBPATH=/tmp/bad \
    MULTI="$(printf 'a\nPATH=/bad')" MixedCase=1 jobs=99 a-b=1 \
    http_proxy=http://127.0.0.1:1 https_proxy=http://127.0.0.1:1 \
    all_proxy=http://127.0.0.1:1 no_proxy=localhost \
    sh "$blcr_dir/scrub.sh" "arg 1" "arg2"
_re_rc=0
env -i PATH="$PATH" _BLOOD_RELEASE_REEXEC=1 CPATH=/tmp/bad sh "$blcr_dir/scrub.sh" "arg 1" "arg2" >"$last_out" 2>"$last_err" || _re_rc=$?
assert_ok "reexec_clean_env fails closed (exit 2) when guard is preset with dirty env" test "$_re_rc" -eq 2
# End-to-end check against the real script: a stub seed sees no ambient CPATH or overrides.
# Stage the preflight-checked paths in a scratch root so sparse checkouts (e.g. !/apps/ in
# skill-drift) still reach the seed --version probe without touching the checkout.
blcr_root=$blcr_dir/repo
mkdir -p "$blcr_root/compiler/ir" "$blcr_root/apps/bdev" "$blcr_root/pkg/binfmt" "$blcr_root/pkg/tar" "$blcr_root/tools" || exit 2
cp "$blcr" "$blcr_root/tools/build-linux-compiler-release.sh" || exit 2
cp "$here/release-tarball-lib.sh" "$blcr_root/tools/release-tarball-lib.sh" || exit 2
cp "$here/../compiler/ir/version.blood" "$blcr_root/compiler/ir/version.blood" || exit 2
for _pf in apps/bdev/package.blood pkg/binfmt/package.blood pkg/tar/package.blood \
    tools/smoke-linux-compiler-release.sh tools/linux-glibc228-compat.c \
    tools/bootstrap-members.txt tools/stage-bootstrap-ws.sh; do
    : > "$blcr_root/$_pf" || exit 2
done
cat > "$blcr_dir/bin/stub-seed" <<'SEED_EOF'
#!/bin/sh
env > "$0.env"
echo "blood 0.0.0-stub"
SEED_EOF
chmod +x "$blcr_dir/bin/stub-seed" || exit 2
env -i PATH="$PATH" CPATH=/tmp/bad BLOOD_EMIT_RELOCS=1 BLOOD_TOOLCHAIN_AUTO=1 \
    BLOOD_NATIVE_TARGET=wasm32-wasi BLOOD_LD=/bin/false MixedCase=1 a-b=1 \
    sh "$blcr_root/tools/build-linux-compiler-release.sh" "$blcr_dir/bin/stub-seed" "$blcr_dir/no-such-sysroot" "$blcr_dir/out" >"$last_out" 2>"$last_err" || true
assert_ok "build-linux-compiler-release.sh strips ambient env and sets BLOOD_TOOLCHAIN=local for seed --version" \
    sh -c '[ -s "$1" ] && grep -qx "BLOOD_TOOLCHAIN=local" "$1" && ! grep -qE "^(CPATH|BLOOD_EMIT_RELOCS|BLOOD_TOOLCHAIN_AUTO|BLOOD_NATIVE_TARGET|BLOOD_LD|MixedCase|a-b)=" "$1"' _ "$blcr_dir/bin/stub-seed.env"
[ -s "$blcr_dir/bin/stub-seed.env" ] || sed 's/^/      stderr: /' "$last_err" >&2
assert_ok "build-linux-compiler-release.sh sets BLOOD_TOOLCHAIN=local on BLOOD_HOST_BLOOD --version" \
    grep -qF 'hb_raw=$(BLOOD_TOOLCHAIN=local "$host_blood" --version 2>&1)' "$blcr"
assert_ok "build-linux-compiler-release.sh binds and defers INT trap (130)" \
    sh -c 'grep -qF "trap '\''trap \"\" HUP INT TERM; exit 130'\'' INT" "$1" && grep -qF "pgo_pending_sig=130'\'' INT" "$1"' _ "$blcr"

pgo_tdir=$work/blcr-pgo
mkdir -p "$pgo_tdir/bin" || exit 2
# Extract the production cleanup/trap installation block verbatim (no test-installed traps).
{
    printf 'set -eu\nwork=\nkeep=0\n'
    sed -n '/^die() {/,/^target=linux-x86_64$/{ /^target=/d; p; }' "$blcr"
    for _fn in resolve_pgo_train_jobs log_cpu_topology pgo_lsp_msg pgo_copy_dir \
        pgo_exec_step pgo_start_step pgo_finish_step pgo_run_step run_pgo_train; do
        sed -n "/^${_fn}() {/,/^}$/p" "$blcr"
    done
} > "$pgo_tdir/lib.sh" || exit 2
assert_ok "extracted PGO helpers and traps parse under POSIX sh" sh -n "$pgo_tdir/lib.sh"

for _case in "1::1" "01::1" "2::2" "3::2" "4::2" "04::2" "08::2" "16::2" "32::2" "16:1:1" "16:4:4" "16:04:4" "16:08:8" "4:8:8" "16:4096:4096"; do
    _bj=${_case%%:*}; _rest=${_case#*:}; _ov=${_rest%%:*}; _want=${_rest#*:}
    _got=$(sh -c '. "$1"; resolve_pgo_train_jobs "$2" "$3"; printf "%s" "$pgo_train_jobs"' _ "$pgo_tdir/lib.sh" "$_bj" "$_ov" 2>"$last_err") || _got="ERR:$?"
    if [ "$_got" = "$_want" ]; then
        pass "resolve_pgo_train_jobs jobs=$_bj override='${_ov}' -> $_want"
    else
        bad "resolve_pgo_train_jobs jobs=$_bj override='${_ov}' got='$_got' want='$_want' err=$(cat "$last_err")"
    fi
done
for _bad in 0 00 -1 abc 4097 99999999999; do
    _brc=0
    sh -c '. "$1"; resolve_pgo_train_jobs 8 "$2"' _ "$pgo_tdir/lib.sh" "$_bad" >"$last_out" 2>"$last_err" || _brc=$?
    if [ "$_brc" -eq 2 ]; then
        pass "resolve_pgo_train_jobs rejects '$_bad' (exit 2)"
    else
        bad "resolve_pgo_train_jobs accepted '$_bad' (rc=$_brc)"
    fi
done
# Verify BLOOD_JOBS keeps accepting leading zeros (e.g. 04) and rejecting 0/00.
_bj_snip=$(sed -n '/^jobs=\${BLOOD_JOBS:-2}$/,/^\[ "\$jobs" -ge 1 \]/p' "$blcr")
assert_ok "BLOOD_JOBS=04 remains accepted" env BLOOD_JOBS=04 sh -c '. "$1"; eval "$2"; [ "$jobs" -eq 4 ]' _ "$pgo_tdir/lib.sh" "$_bj_snip"
assert_ok "BLOOD_JOBS=00 remains rejected" sh -c '! env BLOOD_JOBS=00 sh -c ". \"\$1\"; eval \"\$2\"" _ "$1" "$2" 2>/dev/null' _ "$pgo_tdir/lib.sh" "$_bj_snip"

printf '#!/bin/sh\nprintf "32\\n"\n' > "$pgo_tdir/bin/nproc"
printf '#!/bin/sh\nshift\nexec "$@"\n' > "$pgo_tdir/bin/timeout"
cat > "$pgo_tdir/bin/lscpu" <<'EOF'
#!/bin/sh
printf 'Model name:          TestCPU: Rev 2\n'
printf 'L3 cache:            128 MiB (4 instances)\n'
printf 'NUMA node0 CPU(s):   0-15\n'
printf 'Flags:               ignored_flag\n'
EOF
chmod +x "$pgo_tdir/bin/nproc" "$pgo_tdir/bin/lscpu" "$pgo_tdir/bin/timeout" || exit 2
run_ok "log_cpu_topology prints stubbed nproc and lscpu" \
    env PATH="$pgo_tdir/bin:$PATH" sh -c '. "$1"; log_cpu_topology' _ "$pgo_tdir/lib.sh"
assert_ok "log_cpu_topology includes nproc, Model name colon, L3, NUMA and omits Flags" \
    sh -c 'grep -q "^  cpu-topo   nproc=32 " "$1" && grep -qxF "  lscpu      Model name: TestCPU: Rev 2" "$1" && grep -qxF "  lscpu      L3 cache: 128 MiB (4 instances)" "$1" && grep -qxF "  lscpu      NUMA node0 CPU(s): 0-15" "$1" && ! grep -q ignored_flag "$1"' _ "$last_out"

mk_pgo_work() {
    _pw="$pgo_tdir/$1"; _pr="$pgo_tdir/$1-rec"
    chmod -R u+rwX "$_pw" 2>/dev/null || :
    rm -rf "$_pw" "$_pr"
    mkdir -p "$_pw/bin" "$_pw/logs" "$_pw/tmp" "$_pw/home" "$_pw/profraw" "$_pw/src" "$_pr" || exit 2
    printf 'key\n' > "$_pw/home/plan.key"
    cat > "$_pw/bin/blood-pgo-gen" <<'EOF'
#!/bin/sh
set -eu
rec=$STUB_REC
base=${LLVM_PROFILE_FILE##*/}
id=${base#blood-}; id=${id%%-%p-*}
db=$2
if [ "$id" = check ]; then
    mkdir -p "$db/k2"
    printf 'sealed\n' > "$db/k2/sentinel"
    chmod 0444 "$db/k2/sentinel"
else
    [ -f "$rec/check.done" ] || { printf 'ORDER_ERR: %s before check\n' "$id" >&2; exit 91; }
    [ -f "$db/k2/sentinel" ] && [ -f "$HOME/plan.key" ] || { printf 'COPY_ERR: %s missing sentinel\n' "$id" >&2; exit 93; }
fi
if [ "$id" = lsp ]; then
    for s in show-sig show-callers show-expanded map lint test; do
        [ -f "$rec/$s.done" ] || { printf 'ORDER_ERR: lsp before %s\n' "$s" >&2; exit 92; }
    done
    cat > "$rec/lsp.stdin"
fi
if [ "$id" = map ] || [ "$id" = emit-ir ]; then
    ls -i "$db/k2/sentinel" | awk '{print $1}' > "$rec/$id.inode"
fi
printf 'jobs=%s threads=%s lto=%s pgen=%s puse=%s home=%s tmp=%s args=%s\n' \
    "${BLOOD_JOBS:-}" "${BLOOD_THREADS:-}" "${BLOOD_LTO:-unset}" \
    "${BLOOD_PGO_GENERATE:-unset}" "${BLOOD_PGO_USE:-unset}" "${HOME:-}" "${TMPDIR:-}" "$*" > "$rec/$id.env"
case " ${STUB_SLEEP_STEPS:-} " in
    *" $id "*)
        if [ "${STUB_SLOW_TERM:-}" = "$id" ]; then
            trap 'trap "" TERM; : > "$rec/$id.termed"; _k=0; while [ ! -f "$rec/$id.release" ] && [ "$_k" -lt 60 ]; do sleep 0.05 2>/dev/null || sleep 1; _k=$((_k + 1)); done; exit 143' TERM
            printf '%s\n' "$$" > "$rec/$id.pid.tmp"; mv "$rec/$id.pid.tmp" "$rec/$id.pid"
            _k=0; while [ "$_k" -lt 600 ]; do sleep 0.05 2>/dev/null || sleep 1; _k=$((_k + 1)); done
            exit 0
        fi
        printf '%s\n' "$$" > "$rec/$id.pid.tmp"; mv "$rec/$id.pid.tmp" "$rec/$id.pid"
        exec sleep 30
        ;;
esac
if [ "${STUB_OVERLAP:-0}" = 1 ]; then
    case $id in
        emit-ir|map)
            : > "$rec/$id.running"; _i=0
            while [ "$_i" -lt 100 ]; do
                if [ -f "$rec/overlapped" ] || { [ -f "$rec/emit-ir.running" ] && [ -f "$rec/map.running" ]; }; then : > "$rec/overlapped"; break; fi
                sleep 0.1 2>/dev/null || sleep 1; _i=$((_i + 1))
            done
            rm -f "$rec/$id.running"
            [ -f "$rec/overlapped" ] || { printf 'OVERLAP_ERR: %s timed out\n' "$id" >&2; exit 94; }
            ;;
    esac
fi
if [ "${STUB_FAIL_STEP:-}" = "$id" ]; then
    for _ws in ${STUB_SLEEP_STEPS:-}; do
        _i=0
        while [ ! -s "$rec/$_ws.pid" ] && [ "$_i" -lt 100 ]; do sleep 0.1 2>/dev/null || sleep 1; _i=$((_i + 1)); done
    done
    printf 'boom from %s\n' "$id" >&2
    exit "${STUB_FAIL_RC:-7}"
fi
[ "$id" != emit-ir ] || { mkdir -p "$TMPDIR/ir" && printf 'ir\n' > "$TMPDIR/ir/a.ll"; }
pfile=$(printf '%s' "$LLVM_PROFILE_FILE" | sed "s/%p/$$/g; s/%m/deadbeef/g")
if [ "${STUB_EMPTY_PROF:-}" = "$id" ]; then : > "$pfile"; else printf 'profraw:%s\n' "$id" > "$pfile"; fi
: > "$rec/$id.done"
EOF
    chmod +x "$_pw/bin/blood-pgo-gen" || exit 2
}

mk_pgo_work w16
run_ok "run_pgo_train parallel-2 (jobs=16, train_jobs=2) succeeds" \
    env PATH="$pgo_tdir/bin:$PATH" STUB_REC="$pgo_tdir/w16-rec" STUB_OVERLAP=1 \
    BLOOD_LTO=thin BLOOD_PGO_GENERATE=/x BLOOD_PGO_USE=/y BLOOD_JOBS=16 \
    sh -c '. "$1"; work=$2; keep=1; jobs=16; resolve_pgo_train_jobs "$jobs" ""; run_pgo_train; printf "COUNT=%s\n" "$profraw_count"' _ "$pgo_tdir/lib.sh" "$pgo_tdir/w16"
assert_ok "parallel-2 reports 9 profraw, mode, overlap and distinct inodes" \
    sh -c 'grep -qxF COUNT=9 "$1" && grep -qF "(train_jobs=2, post_check=parallel-2)" "$1" && test -f "$2/overlapped" && [ "$(cat "$2/emit-ir.inode")" != "$(cat "$2/map.inode")" ]' _ "$last_out" "$pgo_tdir/w16-rec"
assert_ok "parallel-2 emits 9 UTC start and 9 UTC done lines" \
    sh -c '[ "$(grep -cE "^  \[[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}Z\] pgo-step   [^ ]+ start \(jobs=2\)$" "$1")" -eq 9 ] && [ "$(grep -cE "^  \[[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}Z\] pgo-step   [^ ]+ done rc=0 elapsed=[0-9]+s$" "$1")" -eq 9 ]' _ "$last_out"
for _s in check emit-ir; do
    assert_ok "parallel-2 step $_s uses primary db/home and caps jobs=2 threads=2" \
        grep -qF "jobs=2 threads=2 lto=unset pgen=unset puse=unset home=$pgo_tdir/w16/home tmp=$pgo_tdir/w16/tmp/pgo-train-$_s args=--db $pgo_tdir/w16/train-db " "$pgo_tdir/w16-rec/$_s.env"
done
for _s in show-sig show-callers show-expanded map lint test lsp; do
    assert_ok "parallel-2 aux step $_s uses isolated db/home and caps jobs=2 threads=2" \
        grep -qF "jobs=2 threads=2 lto=unset pgen=unset puse=unset home=$pgo_tdir/w16/home-aux tmp=$pgo_tdir/w16/tmp/pgo-train-$_s args=--db $pgo_tdir/w16/train-db-aux " "$pgo_tdir/w16-rec/$_s.env"
done
for _s in emit-ir show-sig show-callers show-expanded map lint test; do
    assert_ok "parallel-2 step $_s keeps stock --frozen without --read-only-store" \
        sh -c 'grep -qF -- " --frozen " "$1" && ! grep -qF -- "--read-only-store" "$1"' _ "$pgo_tdir/w16-rec/$_s.env"
done
for _s in check lsp; do
    assert_ok "parallel-2 step $_s omits --frozen and --read-only-store" \
        sh -c '! grep -qE -- "--(frozen|read-only-store)" "$1"' _ "$pgo_tdir/w16-rec/$_s.env"
done
assert_ok "parallel-2 lsp receives initialize, initialized, shutdown and id-less exit" \
    sh -c 'grep -qF "\"method\":\"initialize\"" "$1" && grep -qF "{\"jsonrpc\":\"2.0\",\"method\":\"initialized\",\"params\":{}}" "$1" && grep -qF "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"shutdown\",\"params\":null}" "$1" && grep -qF "{\"jsonrpc\":\"2.0\",\"method\":\"exit\",\"params\":null}" "$1"' _ "$pgo_tdir/w16-rec/lsp.stdin"
assert_ok "parallel-2 cleans up per-step TMPDIRs, train-db-aux (0444 file) and home-aux" \
    sh -c '[ -z "$(find "$1/tmp" -maxdepth 1 -name "pgo-train-*" -print)" ] && [ ! -e "$1/train-db-aux" ] && [ ! -e "$1/home-aux" ]' _ "$pgo_tdir/w16"

for _sj in 1 2 3; do
    mk_pgo_work "ws$_sj"
    run_ok "run_pgo_train serial (jobs=$_sj) succeeds" \
        env PATH="$pgo_tdir/bin:$PATH" STUB_REC="$pgo_tdir/ws$_sj-rec" \
        sh -c '. "$1"; work=$2; keep=1; jobs=$3; resolve_pgo_train_jobs "$jobs" ""; run_pgo_train; printf "COUNT=%s\n" "$profraw_count"' _ "$pgo_tdir/lib.sh" "$pgo_tdir/ws$_sj" "$_sj"
    assert_ok "serial (jobs=$_sj) reports 9 profraw and shares primary train-db" \
        sh -c 'grep -qxF COUNT=9 "$1" && grep -qF post_check=serial "$1" && grep -qF "args=--db $2/train-db " "$3/map.env"' _ "$last_out" "$pgo_tdir/ws$_sj" "$pgo_tdir/ws$_sj-rec"
done

# Aux failure triggers production EXIT cleanup, masks TERM arriving inside cleanup, and stops emit-ir.
mk_pgo_work wfail_aux
env PATH="$pgo_tdir/bin:$PATH" STUB_REC="$pgo_tdir/wfail_aux-rec" STUB_FAIL_STEP=lint STUB_FAIL_RC=5 \
    STUB_SLEEP_STEPS=emit-ir STUB_SLOW_TERM=emit-ir \
    sh -c '. "$1"; work=$2; jobs=4; pgo_train_jobs=2; run_pgo_train' _ "$pgo_tdir/lib.sh" "$pgo_tdir/wfail_aux" >"$last_out" 2>"$last_err" &
_fparent=$!; _fi=0
while [ ! -f "$pgo_tdir/wfail_aux-rec/emit-ir.termed" ] && kill -0 "$_fparent" 2>/dev/null && [ "$_fi" -lt 100 ]; do
    sleep 0.05 2>/dev/null || sleep 1; _fi=$((_fi + 1))
done
kill -TERM "$_fparent" 2>/dev/null || :
sleep 0.15 2>/dev/null || sleep 1
: > "$pgo_tdir/wfail_aux-rec/emit-ir.release"
_frc=0; wait "$_fparent" || _frc=$?
_spid=$(cat "$pgo_tdir/wfail_aux-rec/emit-ir.pid" 2>/dev/null || true)
if [ "$_frc" -eq 2 ] && [ -f "$pgo_tdir/wfail_aux-rec/emit-ir.termed" ] && grep -qF "step 'lint' failed (rc=5" "$last_err" && grep -qF 'boom from lint' "$last_err" && grep -qF 'work directory kept at' "$last_err" && [ -n "$_spid" ] && ! kill -0 "$_spid" 2>/dev/null; then
    pass "parallel-2 reports failing step 'lint', masks TERM during cleanup, and stops emit-ir"
else
    [ -n "$_spid" ] && kill -KILL "$_spid" 2>/dev/null || :
    bad "parallel-2 aux fail/cleanup-mask check failed (rc=$_frc pid=$_spid err=$(cat "$last_err"))"
fi

mk_pgo_work wfail_ir
_frc=0
env PATH="$pgo_tdir/bin:$PATH" STUB_REC="$pgo_tdir/wfail_ir-rec" STUB_FAIL_STEP=emit-ir STUB_FAIL_RC=9 \
    sh -c '. "$1"; work=$2; jobs=8; pgo_train_jobs=2; run_pgo_train' _ "$pgo_tdir/lib.sh" "$pgo_tdir/wfail_ir" >"$last_out" 2>"$last_err" || _frc=$?
if [ "$_frc" -eq 2 ] && grep -qF "step 'emit-ir' failed (rc=9" "$last_err" && grep -qF 'boom from emit-ir' "$last_err"; then
    pass "parallel-2 reports failing emit-ir step and log tail"
else
    bad "parallel-2 emit-ir failure check failed (rc=$_frc err=$(cat "$last_err"))"
fi

mk_pgo_work wchk
_frc=0
env PATH="$pgo_tdir/bin:$PATH" STUB_REC="$pgo_tdir/wchk-rec" STUB_FAIL_STEP=check STUB_FAIL_RC=3 \
    sh -c '. "$1"; work=$2; jobs=8; pgo_train_jobs=2; run_pgo_train' _ "$pgo_tdir/lib.sh" "$pgo_tdir/wchk" >"$last_out" 2>"$last_err" || _frc=$?
if [ "$_frc" -eq 2 ] && grep -qF "step 'check' failed (rc=3" "$last_err" && [ ! -f "$pgo_tdir/wchk-rec/map.env" ]; then
    pass "run_pgo_train stops before post-check steps when check fails"
else
    bad "run_pgo_train check failure did not stop early (rc=$_frc err=$(cat "$last_err"))"
fi

mk_pgo_work wempty
_frc=0
env PATH="$pgo_tdir/bin:$PATH" STUB_REC="$pgo_tdir/wempty-rec" STUB_EMPTY_PROF=map \
    sh -c '. "$1"; work=$2; jobs=4; pgo_train_jobs=2; run_pgo_train' _ "$pgo_tdir/lib.sh" "$pgo_tdir/wempty" >"$last_out" 2>"$last_err" || _frc=$?
if [ "$_frc" -eq 2 ] && grep -qF "step 'map' produced no non-empty .profraw" "$last_err"; then
    pass "run_pgo_train fails closed when a step writes an empty .profraw"
else
    bad "run_pgo_train empty profraw check failed (rc=$_frc err=$(cat "$last_err"))"
fi

# Top-level production traps must run cleanup and remove work before any pgo_start_step call.
for _pcase in "HUP:129" "TERM:143"; do
    _psig=${_pcase%%:*}; _pwant=${_pcase#*:}
    mkdir -p "$pgo_tdir/wpre_$_psig" || exit 2
    _prc=0
    sh -c '. "$1"; work=$2; kill -"$3" "$$"; :' _ "$pgo_tdir/lib.sh" "$pgo_tdir/wpre_$_psig" "$_psig" >"$last_out" 2>"$last_err" || _prc=$?
    if [ "$_prc" -eq "$_pwant" ] && [ ! -e "$pgo_tdir/wpre_$_psig" ]; then
        pass "top-level $_psig trap exits $_pwant and removes work dir before pgo_start_step"
    else
        bad "top-level $_psig trap failed (rc=$_prc want=$_pwant exists=$(test -e "$pgo_tdir/wpre_$_psig" && echo yes || echo no))"
    fi
done

# Production traps (keep=0): SIGTERM mid-parallel-2 plus a second TERM and HUP during cleanup.
mk_pgo_work wterm
env PATH="$pgo_tdir/bin:$PATH" STUB_REC="$pgo_tdir/wterm-rec" STUB_SLEEP_STEPS="emit-ir map" STUB_SLOW_TERM=emit-ir \
    sh -c '. "$1"; work=$2; jobs=8; pgo_train_jobs=2; run_pgo_train' _ "$pgo_tdir/lib.sh" "$pgo_tdir/wterm" >"$last_out" 2>"$last_err" &
_tparent=$!; _ti=0
while { [ ! -s "$pgo_tdir/wterm-rec/emit-ir.pid" ] || [ ! -s "$pgo_tdir/wterm-rec/map.pid" ]; } && [ "$_ti" -lt 100 ]; do
    sleep 0.1 2>/dev/null || sleep 1; _ti=$((_ti + 1))
done
_spid_ir=$(cat "$pgo_tdir/wterm-rec/emit-ir.pid" 2>/dev/null || true)
_spid_map=$(cat "$pgo_tdir/wterm-rec/map.pid" 2>/dev/null || true)
kill -TERM "$_tparent" 2>/dev/null || :
_ti=0
while [ ! -f "$pgo_tdir/wterm-rec/emit-ir.termed" ] && kill -0 "$_tparent" 2>/dev/null && [ "$_ti" -lt 100 ]; do
    sleep 0.05 2>/dev/null || sleep 1; _ti=$((_ti + 1))
done
kill -TERM "$_tparent" 2>/dev/null || :
kill -HUP "$_tparent" 2>/dev/null || :
sleep 0.15 2>/dev/null || sleep 1
: > "$pgo_tdir/wterm-rec/emit-ir.release"
_trc=0; wait "$_tparent" || _trc=$?
if [ "$_trc" -eq 143 ] && [ -f "$pgo_tdir/wterm-rec/emit-ir.termed" ] && [ -n "$_spid_ir" ] && [ -n "$_spid_map" ] && ! kill -0 "$_spid_ir" 2>/dev/null && ! kill -0 "$_spid_map" 2>/dev/null && [ ! -e "$pgo_tdir/wterm" ]; then
    pass "repeated SIGTERM/SIGHUP mid-parallel-2 exits 143, stops both children and removes work dir"
else
    [ -n "$_spid_ir" ] && kill -KILL "$_spid_ir" 2>/dev/null || :
    [ -n "$_spid_map" ] && kill -KILL "$_spid_map" 2>/dev/null || :
    bad "SIGTERM parent cleanup failed (rc=$_trc ir=$_spid_ir map=$_spid_map exists=$(test -e "$pgo_tdir/wterm" && echo yes || echo no) err=$(cat "$last_err"))"
fi

# Cancellation injected strictly between `pgo_exec_step ... &` and PID registration (both slots).
awk '{ print } /pgo_exec_step .* &$/ { print "    printf \"%s\\n\" \"$!\" > \"$REG_PID_FILE\"; for _rs in $REG_SIGS; do kill -\"$_rs\" \"$$\"; done" }' \
    "$pgo_tdir/lib.sh" > "$pgo_tdir/lib-reg.sh" || exit 2
assert_ok "registration-window probe hooked pgo_exec_step launch" grep -qF 'REG_PID_FILE' "$pgo_tdir/lib-reg.sh"
for _rcase in "fg:check:HUP TERM:129" "ir:emit-ir:TERM:143"; do
    _rslot=${_rcase%%:*}; _rr=${_rcase#*:}; _rid=${_rr%%:*}; _rr=${_rr#*:}; _rsigs=${_rr%%:*}; _rwant=${_rr#*:}
    mk_pgo_work "wreg_$_rslot"
    if [ "$_rslot" = ir ]; then
        mkdir -p "$pgo_tdir/wreg_ir/train-db/k2"
        printf 'sealed\n' > "$pgo_tdir/wreg_ir/train-db/k2/sentinel"
        : > "$pgo_tdir/wreg_ir-rec/check.done"
    fi
    _rpidf="$pgo_tdir/wreg_$_rslot-rec/reg.pid"
    _rrc=0
    env PATH="$pgo_tdir/bin:$PATH" STUB_REC="$pgo_tdir/wreg_$_rslot-rec" STUB_SLEEP_STEPS="$_rid" \
        REG_PID_FILE="$_rpidf" REG_SIGS="$_rsigs" \
        sh -c '. "$1"; work=$2; pgo_train_jobs=2; pgo_start_step "$3" "$4" "$work/train-db" "$work/home"' \
        _ "$pgo_tdir/lib-reg.sh" "$pgo_tdir/wreg_$_rslot" "$_rslot" "$_rid" >"$last_out" 2>"$last_err" || _rrc=$?
    _rpid=$(cat "$_rpidf" 2>/dev/null || true)
    if [ "$_rrc" -eq "$_rwant" ] && [ -n "$_rpid" ] && ! kill -0 "$_rpid" 2>/dev/null && [ ! -e "$pgo_tdir/wreg_$_rslot" ]; then
        pass "signal ($_rsigs) during $_rslot PID registration exits $_rwant, stops child and removes work dir"
    else
        [ -n "$_rpid" ] && kill -KILL "$_rpid" 2>/dev/null || :
        bad "registration-window signal ($_rslot/$_rsigs) failed (rc=$_rrc want=$_rwant pid=$_rpid exists=$(test -e "$pgo_tdir/wreg_$_rslot" && echo yes || echo no))"
    fi
done
# Stale slot pointing at a live non-child (even with matching start token) must stay untouched
# across initial TERM, retries and KILL escalation, while a stubborn owned child is stopped.
mkdir -p "$pgo_tdir/wstale" "$pgo_tdir/wstale-rec" || exit 2
sh -c 'trap ": > \"$1/nc.termed\"; exit 143" TERM; : > "$1/nc.ready"; _k=0; while [ "$_k" -lt 600 ]; do sleep 0.05 2>/dev/null || sleep 1; _k=$((_k + 1)); done' _ "$pgo_tdir/wstale-rec" &
_nc_pid=$!; _si=0
while [ ! -f "$pgo_tdir/wstale-rec/nc.ready" ] && [ "$_si" -lt 100 ]; do sleep 0.05 2>/dev/null || sleep 1; _si=$((_si + 1)); done
_nc_start=$(sh -c '. "$1"; pgo_read_proc "$2" && printf "%s" "$pgo_ps_start"' _ "$pgo_tdir/lib.sh" "$_nc_pid" 2>/dev/null || true)
_src=0
sh -c '
    . "$1"; work=$2; rec=$3
    sh -c "trap \"\" TERM; : > \"$rec/own.ready\"; _k=0; while [ \"\$_k\" -lt 600 ]; do sleep 0.05 2>/dev/null || sleep 1; _k=\$((_k + 1)); done" &
    pgo_fg_pid=$!
    pgo_read_proc "$pgo_fg_pid" && pgo_fg_start=$pgo_ps_start
    printf "%s\n" "$pgo_fg_pid" > "$rec/own.pid"
    _k=0; while [ ! -f "$rec/own.ready" ] && [ "$_k" -lt 100 ]; do sleep 0.05 2>/dev/null || sleep 1; _k=$((_k + 1)); done
    pgo_ir_pid=$4; pgo_ir_start=$5
    kill -TERM "$$"; :
' _ "$pgo_tdir/lib.sh" "$pgo_tdir/wstale" "$pgo_tdir/wstale-rec" "$_nc_pid" "$_nc_start" >"$last_out" 2>"$last_err" || _src=$?
_own_pid=$(cat "$pgo_tdir/wstale-rec/own.pid" 2>/dev/null || true)
_nc_state=$(sh -c '. "$1"; pgo_read_proc "$2" && printf "%s" "$pgo_ps_state"' _ "$pgo_tdir/lib.sh" "$_nc_pid" 2>/dev/null || true)
case $_nc_state in '' | Z* | X* | x*) _nc_alive=0 ;; *) _nc_alive=1 ;; esac
if [ "$_src" -eq 143 ] && [ -n "$_nc_start" ] && [ "$_nc_alive" -eq 1 ] && [ ! -f "$pgo_tdir/wstale-rec/nc.termed" ] && [ -n "$_own_pid" ] && ! kill -0 "$_own_pid" 2>/dev/null && [ ! -e "$pgo_tdir/wstale" ]; then
    pass "cleanup leaves stale live non-child untouched and SIGKILLs stubborn owned child"
else
    [ -n "$_own_pid" ] && kill -KILL "$_own_pid" 2>/dev/null || :
    bad "stale non-child check failed (rc=$_src nc_start=$_nc_start nc_state=$_nc_state termed=$(test -f "$pgo_tdir/wstale-rec/nc.termed" && echo yes || echo no) own=$_own_pid exists=$(test -e "$pgo_tdir/wstale" && echo yes || echo no))"
fi
kill -TERM "$_nc_pid" 2>/dev/null || :; wait "$_nc_pid" 2>/dev/null || :

# Direct child with mismatched or empty start token is also skipped, and retired slots are not re-signaled.
assert_ok "stop_pgo_bg skips mismatched/empty start token and retires exited slots" \
    sh -c '
        . "$1"
        sleep 30 & _c=$!
        pgo_read_proc "$_c" && _cs=$pgo_ps_start
        pgo_ir_pid=$_c; pgo_ir_start="${_cs}9"; pgo_fg_pid=$_c; pgo_fg_start=
        stop_pgo_bg
        _ok=0
        if [ -z "$pgo_ir_pid$pgo_ir_start$pgo_fg_pid$pgo_fg_start" ] && pgo_child_state "$_c" "$_cs"; then _ok=1; fi
        kill -TERM "$_c" 2>/dev/null || :; wait "$_c" 2>/dev/null || :
        [ "$_ok" -eq 1 ] || exit 1
        # Slot retirement: 111 is alive on initial TERM, gone on tick 0, then "alive" again; must get only 1 signal.
        _n1=0; _n2=0; _k1=0
        pgo_child_state() {
            if [ "$1" = 111 ]; then _n1=$((_n1 + 1)); [ "$_n1" -ne 2 ]; return $?; fi
            _n2=$((_n2 + 1)); [ "$_n2" -le 3 ]
        }
        kill() { [ "$2" != 111 ] || _k1=$((_k1 + 1)); }
        wait() { :; }
        pgo_fg_pid=111; pgo_fg_start=1; pgo_ir_pid=222; pgo_ir_start=2
        stop_pgo_bg
        [ "$_k1" -eq 1 ] && [ "$_n1" -eq 2 ]
    ' _ "$pgo_tdir/lib.sh"
chmod -R u+rwX "$pgo_tdir" 2>/dev/null || :

# --- ci.yml api-diff --upgrade selection ignores user-facing pending notes -------------------
ci_yml=$root/.github/workflows/ci.yml
if [ -f "$ci_yml" ]; then
    ci_dir=$work/ci-api-diff
    mkdir -p "$ci_dir/releases/pending" || exit 2
    printf '# Blood 9.8.7\n\nRemoved `std.only_in_notes`.\n' > "$ci_dir/releases/pending/v9.8.7.md" || exit 2
    printf '# Upgrading to Blood 9.8.7\n\nNo mention here.\n' > "$ci_dir/releases/pending/v9.8.7.upgrade.md" || exit 2
    mkdir -p "$ci_dir/sig" || exit 2
    printf '#!/bin/sh\nprintf "%%s\\n" "$@"\n' > "$ci_dir/bdev" || exit 2
    chmod +x "$ci_dir/bdev" || exit 2
    {
        printf 'set -euo pipefail\ncd %s\nBDEV=%s/bdev\nSIG_DIR=%s/sig\nBASE_REF=HEAD^1\n' "$ci_dir" "$ci_dir" "$ci_dir"
        sed -n '/^          upgrade_args=()$/,/^            > "\$SIG_DIR\/diff\.md" || rc=\$?$/p' "$ci_yml" | sed 's/^          //'
        printf 'cat "$SIG_DIR/diff.md"\n'
    } > "$ci_dir/run.sh"
    run_ok "ci.yml api-diff selects only pending .upgrade.md and enables --strict" bash "$ci_dir/run.sh"
    assert_ok "ci.yml api-diff passes v9.8.7.upgrade.md" grep -qxF 'releases/pending/v9.8.7.upgrade.md' "$last_out"
    assert_ok "ci.yml api-diff excludes user-facing v9.8.7.md (notes-only mention cannot pass)" sh -c '! grep -qxF "releases/pending/v9.8.7.md" "$1"' _ "$last_out"
    assert_ok "ci.yml api-diff passes --migrations-base" grep -qxF -- '--migrations-base' "$last_out"
    assert_ok "ci.yml api-diff keeps --strict when .upgrade.md exists" grep -qxF -- '--strict' "$last_out"
    rm -f "$ci_dir/releases/pending/v9.8.7.upgrade.md"
    run_ok "ci.yml api-diff still runs --strict without pending .upgrade.md" bash "$ci_dir/run.sh"
    assert_ok "ci.yml api-diff passes --migrations-base without pending .upgrade.md" grep -qxF -- '--migrations-base' "$last_out"
    assert_ok "ci.yml api-diff keeps --strict without pending .upgrade.md" grep -qxF -- '--strict' "$last_out"
fi

# --- release-tool.yml / lib.sh tag_and_release_checksums retry & fail-closed checks -----------
rel_lib=$root/.github/release/lib.sh
rel_yml=$root/.github/workflows/release-tool.yml
if [ -f "$rel_lib" ] && command -v bash >/dev/null 2>&1 && command -v jq >/dev/null 2>&1; then
    tr_dir=$work/tag-release-checksums
    mkdir -p "$tr_dir/bin" || exit 2
    cat > "$tr_dir/bin/gh" <<'GHSTUB'
#!/usr/bin/env bash
set -eu
printf 'CALL: %s\n' "$*" >> "$GH_LOG"
case "$1 $2" in
  "api repos/example/repo/git/ref/tags/bsed-v0.1.0")
    case "$TAG_MODE" in
      missing) echo "gh: Not Found (HTTP 404)" >&2; exit 1 ;;
      err500) echo "gh: Internal Server Error (HTTP 500)" >&2; exit 1 ;;
      light_ok) printf '{"object":{"type":"commit","sha":"%s"}}\n' "$GOOD_SHA" ;;
      light_bad) printf '{"object":{"type":"commit","sha":"%s"}}\n' "$BAD_SHA" ;;
      annot_ok|annot_bad) printf '{"object":{"type":"tag","sha":"%s"}}\n' "$TAG_OBJ" ;;
    esac ;;
  "api repos/example/repo/git/tags/"*)
    if [ "$TAG_MODE" = annot_ok ]; then
      printf '{"object":{"type":"commit","sha":"%s"}}\n' "$GOOD_SHA"
    else
      printf '{"object":{"type":"commit","sha":"%s"}}\n' "$BAD_SHA"
    fi ;;
  "api repos/example/repo/git/refs") echo '{}' ;;
  "release view")
    case "$REL_MODE" in
      missing) echo "release not found" >&2; exit 1 ;;
      err500) echo "gh: HTTP 502" >&2; exit 1 ;;
      draft) echo '{"isDraft":true,"assets":[{"name":"SHA256SUMS.txt","state":"uploaded"}]}' ;;
      no_asset) echo '{"isDraft":false,"assets":[]}' ;;
      starter) echo '{"isDraft":false,"assets":[{"name":"SHA256SUMS.txt","state":"starter"}]}' ;;
      dup) echo '{"isDraft":false,"assets":[{"name":"SHA256SUMS.txt","state":"uploaded"},{"name":"SHA256SUMS.txt","state":"uploaded"}]}' ;;
      ok|bad_bytes) echo '{"isDraft":false,"assets":[{"name":"SHA256SUMS.txt","state":"uploaded"}]}' ;;
    esac ;;
  "release download")
    dir=""
    while [ $# -gt 0 ]; do
      if [ "$1" = "--dir" ]; then dir="$2"; shift 2; else shift; fi
    done
    if [ "$REL_MODE" = bad_bytes ]; then printf 'stale\n' > "$dir/SHA256SUMS.txt"; else cp "$GOOD_SUMS" "$dir/SHA256SUMS.txt"; fi ;;
  "release create") echo "https://example.invalid/release" ;;
  *) echo "unexpected gh call: $*" >&2; exit 99 ;;
esac
GHSTUB
    chmod +x "$tr_dir/bin/gh" || exit 2
    cat > "$tr_dir/run.sh" <<'TRRUN'
set -euo pipefail
lib=$1 dir=$2
. "$lib"
export GOOD_SHA=1111111111111111111111111111111111111111
export BAD_SHA=2222222222222222222222222222222222222222
export TAG_OBJ=3333333333333333333333333333333333333333
export GOOD_SUMS="$dir/SHA256SUMS.txt"
printf 'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa  bsed-0.1.0-linux-x64.tar.gz\n' > "$GOOD_SUMS"
good_digest=$(sha256_of "$GOOD_SUMS")
bad_digest=0000000000000000000000000000000000000000000000000000000000000000
export PATH="$dir/bin:$PATH"
cases=(
  "fresh:missing:missing:ok:tagcreate"
  "retry_light:light_ok:ok:ok:nocreate"
  "retry_annot:annot_ok:ok:ok:nocreate"
  "tag_ok_new_rel:light_ok:missing:ok:create"
  "tag_mismatch:light_bad:missing:fail:nocreate"
  "annot_mismatch:annot_bad:missing:fail:nocreate"
  "tag_err500:err500:missing:fail:noref"
  "rel_err500:light_ok:err500:fail:nocreate"
  "rel_draft:light_ok:draft:fail:nodl"
  "rel_no_asset:light_ok:no_asset:fail:nodl"
  "rel_starter:light_ok:starter:fail:nodl"
  "rel_dup:light_ok:dup:fail:nodl"
  "rel_bad_bytes:light_ok:bad_bytes:fail:nocreate"
)
for row in "${cases[@]}"; do
  IFS=: read -r name tm rm want check <<< "$row"
  log="$dir/log-$name"; : > "$log"
  rc=0
  GH_LOG="$log" TAG_MODE="$tm" REL_MODE="$rm" \
    bash -c '. "$1"; shift; tag_and_release_checksums "$@"' _ "$lib" \
    example/repo bsed 0.1.0 "$GOOD_SHA" "$GOOD_SUMS" "$good_digest" \
    >"$dir/out-$name" 2>&1 || rc=$?
  if [ "$want" = ok ] && [ "$rc" -ne 0 ]; then cat "$dir/out-$name" >&2; echo "FAIL $name rc=$rc" >&2; exit 1; fi
  if [ "$want" = fail ] && [ "$rc" -eq 0 ]; then echo "FAIL $name expected non-zero" >&2; exit 1; fi
  case "$check" in
    tagcreate)
      if ! grep -qF "git/refs -f ref=refs/tags/bsed-v0.1.0 -f sha=$GOOD_SHA" "$log"; then echo "FAIL $name missing tag create" >&2; exit 1; fi
      if ! grep -qF 'release create bsed-v0.1.0' "$log" || ! grep -qF -- '--verify-tag' "$log" || ! grep -qF -- '--latest=false' "$log"; then echo "FAIL $name missing release create flags" >&2; exit 1; fi ;;
    create)
      if grep -qF 'git/refs' "$log"; then echo "FAIL $name unexpected tag create" >&2; exit 1; fi
      if ! grep -qF 'release create bsed-v0.1.0' "$log" || ! grep -qF -- '--verify-tag' "$log" || ! grep -qF -- '--latest=false' "$log"; then echo "FAIL $name missing release create flags" >&2; exit 1; fi ;;
    nocreate)
      if grep -qF 'release create' "$log"; then echo "FAIL $name unexpected release create" >&2; exit 1; fi ;;
    nodl)
      if grep -qF 'release download' "$log" || grep -qF 'release create' "$log"; then echo "FAIL $name unexpected download/create" >&2; exit 1; fi ;;
    noref)
      if grep -qF 'git/refs' "$log" || grep -qF 'release create' "$log"; then echo "FAIL $name unexpected ref/create" >&2; exit 1; fi ;;
  esac
done
# Local artifact digest mismatch must fail closed before calling gh.
: > "$dir/log-badlocal"
if GH_LOG="$dir/log-badlocal" TAG_MODE=missing REL_MODE=missing \
    tag_and_release_checksums example/repo bsed 0.1.0 "$GOOD_SHA" "$GOOD_SUMS" "$bad_digest" >/dev/null 2>&1; then
  echo "FAIL bad_local expected non-zero" >&2; exit 1
fi
if [ -s "$dir/log-badlocal" ]; then echo "FAIL bad_local called gh" >&2; exit 1; fi
TRRUN
    run_ok "tag_and_release_checksums handles fresh, retry, and fail-closed cases (14/14)" bash "$tr_dir/run.sh" "$rel_lib" "$tr_dir"
    if [ -f "$rel_yml" ]; then
        assert_ok "release-tool.yml delegates tag/release checksums to tag_and_release_checksums" grep -q 'tag_and_release_checksums ' "$rel_yml"
    fi
fi

printf '\n'
if [ "$fail" -gt 0 ]; then
    printf 'stage-compiler-share-test: FAILED: %s of %s check(s) failed\n' "$fail" "$total"
    exit 1
fi
printf 'stage-compiler-share-test: ok: %s check(s)\n' "$total"
