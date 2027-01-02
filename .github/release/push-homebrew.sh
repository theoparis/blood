#!/usr/bin/env bash
# push-homebrew.sh <tool> <formula> <version> [expected-sha256]: pushes the rendered formula
# (checked with brew in a job without secrets) to anomalyco/homebrew-tap as <tool>.rb with
# HOMEBREW_TAP_DEPLOY_KEY. When expected-sha256 is passed, the formula must match it. A formula
# that already matches is left alone, so reruns are no-ops.
. "$(dirname "$0")/lib.sh"

[ $# -eq 3 ] || [ $# -eq 4 ] || die "usage: push-homebrew.sh <tool> <formula> <version> [expected-sha256]"
tool=$1 formula=$2 version=$3
is_tool_name "$tool" || die "Invalid tool name '$tool'."
is_semver "$version" || die "Invalid version '$version'."
: "${HOMEBREW_TAP_DEPLOY_KEY:?Set HOMEBREW_TAP_DEPLOY_KEY to the tap deploy key}"
formula_dir=$(dirname -- "$formula")
[ -d "$formula_dir" ] && [ ! -L "$formula_dir" ] || die "The formula directory is missing or not a real directory."
[ -f "$formula" ] && [ ! -L "$formula" ] || die "The formula is missing or not a regular file."
if [ $# -eq 4 ]; then
  expected_sha=$4
  is_sha256 "$expected_sha" || die "Invalid expected formula SHA-256."
  [ "$(sha256_of "$formula")" = "$expected_sha" ] || die "Staged formula SHA-256 does not match the published metadata."
fi
grep -Fxq "  version \"$version\"" "$formula" || die "The formula is not version $version."
temporary=$(mktemp -d)
trap 'rm -rf "$temporary"' EXIT
(umask 077 && printf '%s\n' "$HOMEBREW_TAP_DEPLOY_KEY" > "$temporary/key")
# github.com's published ED25519 host key.
echo 'github.com ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIOMqqnkVzrm0SdG6UOoqKLsabgH5C9okWi0dh2l9GKJl' > "$temporary/known_hosts"
export GIT_SSH_COMMAND="ssh -i $temporary/key -o IdentitiesOnly=yes -o UserKnownHostsFile=$temporary/known_hosts -o StrictHostKeyChecking=yes"
git clone -q --depth 1 git@github.com:anomalyco/homebrew-tap.git "$temporary/tap"
rm -f "$temporary/tap/$tool.rb"
cp "$formula" "$temporary/tap/$tool.rb"
cd "$temporary/tap"
git add "$tool.rb"
if git diff --cached --quiet; then
  echo "anomalyco/tap/$tool already serves $version." >&2
  exit 0
fi
git -c user.name='Anomaly release' -c user.email='releases@anoma.ly' commit -qm "$tool $version"
# Another tool's release may push the tap at the same time: rebase onto it and retry.
export GIT_COMMITTER_NAME='Anomaly release' GIT_COMMITTER_EMAIL='releases@anoma.ly'
for attempt in 1 2 3 4 5; do
  git push -q origin HEAD && break
  [ "$attempt" -lt 5 ] || die "Could not push to anomalyco/homebrew-tap."
  git pull -q --rebase --depth 50 origin HEAD
done
echo "https://github.com/anomalyco/homebrew-tap/blob/$(git rev-parse HEAD)/$tool.rb"
