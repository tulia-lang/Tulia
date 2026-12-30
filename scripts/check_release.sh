#!/bin/bash
# Tests a release archive in a container that has neither LLVM nor any other library of tulia.
#
# Usage: scripts/check_release.sh <archive.tar.gz> [image]
# Needs docker or podman. Exit status: 0 when tulia starts from the archive alone, and builds and
# runs programs once a C++ compiler is installed.
set -euo pipefail

if [[ $# -lt 1 || $# -gt 2 ]]; then
  echo "usage: $0 <archive.tar.gz> [image]" >&2
  exit 2
fi
archive="$(realpath "$1")"
image="${2:-docker.io/library/ubuntu:26.04}"
engine="$(command -v docker || command -v podman)" || {
  echo "$0: needs docker or podman" >&2
  exit 2
}

"$engine" run --rm -i -v "${archive}:/archive.tar.gz:ro" "$image" bash -euo pipefail -s << 'INSIDE'
# Braces: bash reads all of this before it starts, so no command can swallow the rest as its input
{
mkdir /opt/tulia /work
tar -C /opt/tulia --strip-components=1 -xzf /archive.tar.gz
cd /work
export PATH="/opt/tulia/bin:$PATH"

echo "== libraries"
ldd /opt/tulia/bin/tulia | tee libraries
if grep 'not found' libraries; then
  echo "a library is missing in the archive" >&2
  exit 1
fi
# Only glibc and the libraries of the C++ compiler may come from the system
if grep '=> /' libraries | grep -v '=> /opt/tulia/' |
  grep -vE '^\s*(lib(c|m|dl|rt|pthread|resolv|stdc\+\+|gcc_s)\.so)'; then
  echo "these libraries come from the system and not from the archive" >&2
  exit 1
fi

echo "== without a C++ compiler"
tulia --version
echo 'fun main() { println("ok"); }' > hello.tul
tulia check hello.tul

echo "== with g++"
apt-get update -qq
DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends g++ > /dev/null
tulia build hello.tul -o hello
test "$(./hello)" = ok
test "$(tulia run hello.tul)" = ok
echo 'println(6 * 7);' | tulia repl --plain --no-history | tee answer
grep -q 42 answer
echo "== the archive works"
} < /dev/null
INSIDE
