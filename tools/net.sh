#!/usr/bin/env bash
# Packs the class library for programs of the .NET Framework, XNA and FNA: Mono's, as wine-mono ships
# it for Windows, with FNA in the place of XNA (licences in NOTICES). Compilers and web servers, which
# no game brings a use for, stay out. Usage: net.sh OUTPUT.zip; NET_WORK keeps the download.
set -euo pipefail

VERSION=11.3.0
SHA256=54a1b0111c3fe4b785eae688af94d27e64995707ad648b6fee8000381b80d298

out=$(realpath -m "$1")
work=${NET_WORK:-$(mktemp -d)}
mkdir -p "$work" "$(dirname "$out")"
archive=$work/wine-mono-$VERSION-x86.tar.xz
if [ ! -f "$archive" ]; then
  curl -fsSL --retry 5 --retry-all-errors -o "$archive.part" "https://dl.winehq.org/wine/wine-mono/$VERSION/wine-mono-$VERSION-x86.tar.xz"
  mv "$archive.part" "$archive"
fi
echo "$SHA256  $archive" | sha256sum -c - >&2
tree=$(mktemp -d)
tar -xJf "$archive" -C "$tree"
cd "$tree/wine-mono-$VERSION"
{
  find lib/mono/4.5 -maxdepth 1 -name '*.dll' | grep -Ev '/(Microsoft\.(CodeAnalysis|Build)|System\.(Web|ServiceModel|Workflow|Reactive)|RabbitMQ)'
  find lib/mono/4.5/Facades -name '*.dll'
  find lib/mono/gac -type f -path '*/Microsoft.Xna.*'
  find lib/mono/gac -type f \( -path '*/WineMono.*' -o -path '*/Microsoft.DirectX*' -o -path '*/Microsoft.VisualBasic*' \)
  for bits in x86 x86_64; do ls lib/$bits/{SDL3,FNA3D,FNAMF,FAudio,MonoPosixHelper}.dll; done
  echo etc/mono/4.5/machine.config
} | LC_ALL=C sort -u > "$tree/list"
# The same files are to make the same package, by which the app knows whether to unpack it anew.
python3 -I -c '
import sys, zipfile
with zipfile.ZipFile(sys.argv[1], "w") as package:
    for name in open(sys.argv[2]).read().split():
        info = zipfile.ZipInfo(name, (2000, 1, 1, 0, 0, 0))
        info.compress_type = zipfile.ZIP_DEFLATED
        with open(name, "rb") as one:
            package.writestr(info, one.read())
' "$out" "$tree/list"
rm -rf "$tree"
ls -l "$out" >&2
