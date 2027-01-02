#!/usr/bin/env bash
# stage-homebrew.sh [--manifest <file>] <tool> <version> <out-dir>: renders <tool>.rb for
# anomalyco/homebrew-tap from the published stable manifest (or <file>). The workflow checks it
# with brew. No secrets.
#
# macOS takes macos-arm64; Linux takes linux-arm64 on arm, and on Intel linux-x64 when the CPU has
# AVX2, else linux-x64-baseline. tools.json's "depends" become depends_on the other tools' formulas.
#
# brew tap and brew readall load every formula on every OS and CPU, and a formula with no URL on
# any of them breaks the whole tap. So every OS and CPU gets a URL: a platform without a build gets
# another build's URL and a depends_on arch: that refuses it at install time.
. "$(dirname "$0")/lib.sh"

manifest_file=
while [ $# -gt 0 ]; do
  case "$1" in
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
[ $# -eq 3 ] || die "usage: stage-homebrew.sh [--manifest <file>] <tool> <version> <out-dir>"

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
# file <target> <indent>: the url and sha256 lines for one target.
file() {
  local url sha
  url=$(manifest_target_url "$m" "$1") || return 1
  sha=$(manifest_target_sha256 "$m" "$1") || return 1
  printf '%surl "https://anoma.ly%s"\n%ssha256 "%s"\n' "$2" "$url" "$2" "$sha"
}
class=$(printf '%s' "$tool" | awk -F- '{ for (i = 1; i <= NF; i++) printf "%s", toupper(substr($i, 1, 1)) substr($i, 2) }')
has macos-arm64 || die "$tool $version has no macos-arm64 target."
has linux-x64 || die "$tool $version has no linux-x64 target."

macos_arm=$(file macos-arm64 "      ")
linux_intel=$(file linux-x64 "      ")
if has linux-x64-baseline; then
  linux_x64_avx2=$(file linux-x64 "        ")
  linux_x64_base=$(file linux-x64-baseline "        ")
  linux_intel="      if Hardware::CPU.avx2?
$linux_x64_avx2
      else
$linux_x64_base
      end"
fi
if has linux-arm64; then
  linux_arch=
  linux_arm=$(file linux-arm64 "      ")
else
  linux_arch="    depends_on arch: :x86_64

    # Arm Linux is refused by depends_on above; this URL only lets brew load the formula there.
"
  linux_arm=$(file linux-x64 "      ")
fi
depends=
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
    depends="${depends:+$depends
}  depends_on \"anomalyco/tap/$dep\""
  done <<< "$raw_deps"
fi
[ -z "$depends" ] || depends="
$depends
"

[ ! -L "$out" ] || die "Output directory $out must not be a symlink."
mkdir -p "$out"
cat > "$out/$tool.rb" <<EOF
class $class < Formula
  desc "$summary"
  homepage "$homepage"
  version "$version"
  license "MIT"
$depends
  on_macos do
    depends_on arch: :arm64

    on_arm do
$macos_arm
    end
    # Intel Macs are refused by depends_on above; this URL only lets brew load the formula there.
    on_intel do
$macos_arm
    end
  end

  on_linux do
$linux_arch    on_arm do
$linux_arm
    end
    on_intel do
$linux_intel
    end
  end

  def install
    bin.install "$tool"
    prefix.install "THIRD-PARTY-NOTICES.md" if File.exist?("THIRD-PARTY-NOTICES.md")
    prefix.install "UNICODE-LICENSE.txt" if File.exist?("UNICODE-LICENSE.txt")
  end

  test do
    assert_match version.to_s, shell_output("#{bin}/$tool --version")
  end
end
EOF
