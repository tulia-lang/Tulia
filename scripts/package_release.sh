#!/bin/bash
# Packages a relocatable Tulia release archive with licence texts and a SHA-256 checksum.
#
# Usage: scripts/package_release.sh <build-dir> <version> <target-name> <out-dir>
# Example: scripts/package_release.sh release 0.1.0 x86_64-linux-gnu dist
set -euo pipefail

if [[ $# -ne 4 ]]; then
  echo "usage: $0 <build-dir> <version> <target-name> <out-dir>" >&2
  exit 2
fi

build_dir="$1"
version="$2"
target_name="$3"
out_dir="$4"
repo_root="$(cd "$(dirname "$0")/.." && pwd)"
archive_stem="tulia-${version}-${target_name}"
stage_root="$(mktemp -d)"
trap 'rm -rf "$stage_root"' EXIT
prefix="${stage_root}/${archive_stem}"

mkdir -p "$out_dir"
cmake --install "$build_dir" --component tulia --prefix "$prefix"

mkdir -p "${prefix}/share/doc/tulia/licenses"
cp "${repo_root}/LICENSE" "${prefix}/share/doc/tulia/licenses/TULIA-LICENSE"

# The licence of every bundled library, from the Debian or Ubuntu package that it came from.
for library in "${prefix}"/lib/tulia/lib*.so.*; do
  if [[ -L "$library" || ! -f "$library" ]]; then continue; fi
  owner="$(dpkg -S "*/$(basename "$library")")"
  package="${owner%%:*}"
  cp "/usr/share/doc/${package}/copyright" "${prefix}/share/doc/tulia/licenses/${package}-LICENSE"
done

if command -v strip > /dev/null; then
  strip --strip-unneeded "${prefix}/bin/tulia" || true
fi

cat > "${prefix}/README.txt" << EOF
Tulia ${version} (${target_name})

Add bin/ to PATH. LLVM and the libraries it needs are included. Building and
running programs also needs a C++ compiler (clang++ or g++) to link them, and a
glibc at least as new as the release notes say.

Bundled licence texts are in share/doc/tulia/licenses/.
EOF

archive_path="${out_dir}/${archive_stem}.tar.gz"
tar -C "$stage_root" --sort=name --owner=0 --group=0 --numeric-owner -czf "$archive_path" "$archive_stem"
(cd "$out_dir" && sha256sum "${archive_stem}.tar.gz" > "${archive_stem}.tar.gz.sha256")

echo "archive: ${archive_path} ($(du -h "$archive_path" | cut -f1))"
if command -v ldd > /dev/null; then
  echo "ldd bin/tulia:"
  ldd "${prefix}/bin/tulia"
fi
if command -v objdump > /dev/null; then
  max_glibc="$(objdump -T "${prefix}/bin/tulia" "${prefix}"/lib/tulia/lib*.so.* 2> /dev/null |
    grep -oE 'GLIBC_[0-9]+\.[0-9]+(\.[0-9]+)?' | sort -Vu | tail -n 1 || true)"
  echo "minimum glibc: ${max_glibc:-unknown}"
fi
