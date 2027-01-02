#!/usr/bin/env bash
# stage-aur.sh [--render-only] [--manifest <file>] <tool> <version> <out-dir>: renders <tool>-bin's
# PKGBUILD and .SRCINFO from the published stable manifest (or <file>), then builds and checks it
# unless --render-only is given. No secrets.
#
# x86_64 takes linux-x64-baseline (linux-x64 needs AVX2 and would SIGILL on older CPUs) and
# aarch64 takes linux-arm64, when the release has them. tools.json's "aur_provides": false keeps a
# package from claiming its tool's name when another AUR package owns it; "depends" become
# optdepends on the tools' own -bin packages.
. "$(dirname "$0")/lib.sh"

render_only=0
manifest_file=
while [ $# -gt 0 ]; do
  case "$1" in
    --render-only) render_only=1; shift ;;
    --manifest)
      [ $# -ge 2 ] && [ -n "$2" ] || die "--manifest requires a file path."
      manifest_file=$2
      shift 2
      ;;
    --) shift; break ;;
    -*) die "Unknown option: $1" ;;
    *) break ;;
  esac
done
[ $# -eq 3 ] || die "usage: stage-aur.sh [--render-only] [--manifest <file>] <tool> <version> <out-dir>"

tool=$1 version=$2 out=$3
is_tool_name "$tool" || die "Invalid tool name '$tool'."
is_semver "$version" || die "Invalid version '$version'."
[ -n "$out" ] || die "Output directory must not be empty."

summary=$(tool_field "$tool" summary)
homepage=$(tool_field "$tool" homepage)
if [ -n "$manifest_file" ]; then
  m=$(read_manifest_file "$manifest_file" "$version")
else
  m=$(manifest "$tool" stable "$version")
fi
has() { jq -es --arg t "$1" 'length == 1 and (.[0] | type == "object") and (.[0].release | type == "object") and (.[0].release.targets | type == "object") and (.[0].release.targets[$t] != null)' <<< "$m" > /dev/null; }

x86=linux-x64
has linux-x64-baseline && x86=linux-x64-baseline
x86_url=$(manifest_target_url "$m" "$x86")
x86_sha=$(manifest_target_sha256 "$m" "$x86")
x86_source="$tool-$version-$x86.tar.gz::https://anoma.ly$x86_url"
arches="'x86_64'"
sources="source_x86_64=(\"$x86_source\")
sha256sums_x86_64=('$x86_sha')"
has_arm=0
if has linux-arm64; then
  has_arm=1
  arm_url=$(manifest_target_url "$m" linux-arm64)
  arm_sha=$(manifest_target_sha256 "$m" linux-arm64)
  arm_source="$tool-$version-linux-arm64.tar.gz::https://anoma.ly$arm_url"
  arches="$arches 'aarch64'"
  sources="$sources
source_aarch64=(\"$arm_source\")
sha256sums_aarch64=('$arm_sha')"
fi
provides=0
claims=
if [ "$(jq -r --arg t "$tool" '.[$t] | if has("aur_provides") then .aur_provides else true end' "$(dirname "$0")/tools.json")" = true ]; then
  provides=1
  claims="provides=('$tool')
conflicts=('$tool')
"
fi
dep_list=()
raw_deps=$(jq -r --arg t "$tool" '
  (if (.[$t] | has("depends")) then .[$t].depends else [] end)
  | if type == "array" then
      .[] | if type == "string" and length > 0 and (contains("\n") | not) and (contains("\r") | not) and (contains("\u0000") | not)
            then . else error("invalid dependency") end
    else error("depends must be an array") end
' "$(dirname "$0")/tools.json")
if [ -n "$raw_deps" ]; then
  while IFS= read -r dep; do
    is_tool_name "$dep" || die "tools.json has invalid dependency '$dep' for $tool."
    dep_list+=("$dep")
  done <<< "$raw_deps"
fi
optdepends=
if [ "${#dep_list[@]}" -gt 0 ]; then
  deps=
  for dep in "${dep_list[@]}"; do
    deps="${deps:+$deps }'$dep-bin'"
  done
  optdepends="optdepends=($deps)
"
fi
[ ! -L "$out" ] || die "Output directory $out must not be a symlink."
mkdir -p "$out"
cat > "$out/PKGBUILD" <<EOF
# Maintainer: Anomaly <releases@anoma.ly>
pkgname=$tool-bin
pkgver=$version
pkgrel=1
pkgdesc="$summary"
arch=($arches)
url="$homepage"
license=('MIT')
$claims${optdepends}depends=('glibc')
options=('!debug' '!strip')
$sources

package() {
  install -Dm755 "\$srcdir/$tool" "\$pkgdir/usr/bin/$tool"
  install -Dm644 "\$srcdir/LICENSE" "\$pkgdir/usr/share/licenses/\$pkgname/LICENSE"
  if [ -f "\$srcdir/UNICODE-LICENSE.txt" ]; then
    install -Dm644 "\$srcdir/UNICODE-LICENSE.txt" "\$pkgdir/usr/share/licenses/\$pkgname/UNICODE-LICENSE.txt"
  fi
  if [ -f "\$srcdir/THIRD-PARTY-NOTICES.md" ]; then
    install -Dm644 "\$srcdir/THIRD-PARTY-NOTICES.md" "\$pkgdir/usr/share/licenses/\$pkgname/THIRD-PARTY-NOTICES.md"
  fi
}
EOF
{
  printf 'pkgbase = %s-bin\n' "$tool"
  printf '\tpkgdesc = %s\n' "$summary"
  printf '\tpkgver = %s\n' "$version"
  printf '\tpkgrel = 1\n'
  printf '\turl = %s\n' "$homepage"
  printf '\tarch = x86_64\n'
  [ "$has_arm" -eq 0 ] || printf '\tarch = aarch64\n'
  printf '\tlicense = MIT\n'
  printf '\tdepends = glibc\n'
  if [ "${#dep_list[@]}" -gt 0 ]; then
    for dep in "${dep_list[@]}"; do
      printf '\toptdepends = %s-bin\n' "$dep"
    done
  fi
  if [ "$provides" -eq 1 ]; then
    printf '\tprovides = %s\n' "$tool"
    printf '\tconflicts = %s\n' "$tool"
  fi
  printf '\toptions = !debug\n'
  printf '\toptions = !strip\n'
  printf '\tsource_x86_64 = %s\n' "$x86_source"
  printf '\tsha256sums_x86_64 = %s\n' "$x86_sha"
  if [ "$has_arm" -eq 1 ]; then
    printf '\tsource_aarch64 = %s\n' "$arm_source"
    printf '\tsha256sums_aarch64 = %s\n' "$arm_sha"
  fi
  printf '\npkgname = %s-bin\n' "$tool"
} > "$out/.SRCINFO"
if [ "$render_only" -eq 0 ]; then
  (
    cd "$out" || exit 1
    makepkg --printsrcinfo > .SRCINFO.makepkg
    if ! cmp -s .SRCINFO .SRCINFO.makepkg; then
      diff -u .SRCINFO .SRCINFO.makepkg >&2 || true
      die "Rendered .SRCINFO differs from makepkg --printsrcinfo."
    fi
    rm -f .SRCINFO.makepkg
    namcap PKGBUILD
    makepkg -f --noconfirm
  )
fi
