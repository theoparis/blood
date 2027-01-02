#!/usr/bin/env bash
# push-aur.sh <tool> <dir> <version> <pkgbuild-sha256> <srcinfo-sha256>: pushes the staged
# <tool>-bin PKGBUILD and .SRCINFO (rendered and tested by stage-aur.sh in a job without secrets)
# to the AUR with AUR_SSH_PRIVATE_KEY after checking them against the expected digests.
. "$(dirname "$0")/lib.sh"

[ $# -eq 5 ] || die "usage: push-aur.sh <tool> <dir> <version> <pkgbuild-sha256> <srcinfo-sha256>"
tool=$1 dir=$2 version=$3 expected_pkgbuild_sha=$4 expected_srcinfo_sha=$5
is_tool_name "$tool" || die "Invalid tool name '$tool'."
is_semver "$version" || die "Invalid version '$version'."
is_sha256 "$expected_pkgbuild_sha" || die "Invalid expected PKGBUILD SHA-256."
is_sha256 "$expected_srcinfo_sha" || die "Invalid expected .SRCINFO SHA-256."
package=$tool-bin
files=(PKGBUILD .SRCINFO)
: "${AUR_SSH_PRIVATE_KEY:?Set AUR_SSH_PRIVATE_KEY to the AUR SSH private key}"
dir="${dir%"${dir##*[!/]}"}"
[ -n "$dir" ] && [ -d "$dir" ] && [ ! -L "$dir" ] || die "The staged directory is missing or not a real directory."
for file in "${files[@]}"; do
  [ -f "$dir/$file" ] && [ ! -L "$dir/$file" ] || die "The staged package lacks a regular $file."
done
[ "$(sha256_of "$dir/PKGBUILD")" = "$expected_pkgbuild_sha" ] || die "Staged PKGBUILD SHA-256 does not match the published metadata."
[ "$(sha256_of "$dir/.SRCINFO")" = "$expected_srcinfo_sha" ] || die "Staged .SRCINFO SHA-256 does not match the published metadata."
grep -Fxq "pkgname=$package" "$dir/PKGBUILD" || die "The staged PKGBUILD is not for $package."
grep -Fxq "pkgver=$version" "$dir/PKGBUILD" || die "The staged PKGBUILD is not version $version."
grep -Fxq "pkgname = $package" "$dir/.SRCINFO" || die "The staged .SRCINFO is not for $package."
grep -Fxq $'\tpkgver = '"$version" "$dir/.SRCINFO" || die "The staged .SRCINFO is not version $version."
temporary=$(mktemp -d)
trap 'rm -rf "$temporary"' EXIT
(umask 077 && printf '%s\n' "$AUR_SSH_PRIVATE_KEY" > "$temporary/key")
# aur.archlinux.org's published ED25519 host key.
echo 'aur.archlinux.org ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIEuBKrPzbawxA/k2g6NcyV5jmqwJ2s+zpgZGZ7tpLIcN' > "$temporary/known_hosts"
export GIT_SSH_COMMAND="ssh -i $temporary/key -o IdentitiesOnly=yes -o UserKnownHostsFile=$temporary/known_hosts -o StrictHostKeyChecking=yes"
# A package that does not exist yet clones empty; the first push creates it.
git clone -q "ssh://aur@aur.archlinux.org/$package.git" "$temporary/aur"
for file in "${files[@]}"; do
  rm -f "$temporary/aur/$file"
  cp "$dir/$file" "$temporary/aur/$file"
done
cd "$temporary/aur"
git add "${files[@]}"
if git diff --cached --quiet; then
  echo "The AUR already has $package $version." >&2
  exit 0
fi
git -c user.name='Anomaly release' -c user.email='releases@anoma.ly' commit -qm "Update to $version"
git push -q origin HEAD:master
echo "https://aur.archlinux.org/packages/$package"
