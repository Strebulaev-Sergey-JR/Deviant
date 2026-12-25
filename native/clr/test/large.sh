#!/usr/bin/env bash
# Checks something with as much C# code as a large game has: the libraries of an open C# compiler.
# The check has to get through by itself, what it takes is told, and one that is broken off has to
# leave a no. Usage: large.sh FOLDER COMMAND..., with the check's own arguments being added
set -euo pipefail
mkdir -p "$1"
cd "$1"
shift
from=https://raw.githubusercontent.com/mono/roslyn-binaries/04556aa2c2fb82bf5d2ce3b59f284f97bf20626b/Microsoft.Net.Compilers/3.5.0
mkdir -p managed store broken
cat > sums <<'SUMS'
75a58ba9e64a42025fe41da63a32111cfc862d32b43a72f6431bc957851e528c  managed/Microsoft.CodeAnalysis.CSharp.dll
9fb7aea32ef39c8c4848a09d3d33fcb3a45df81e93bd8e73236f0a357c596aae  managed/Microsoft.CodeAnalysis.dll
9444b5a41a816b193c033bec199d74cdfc8298ed8300a3c39a4e953dec137494  managed/System.Buffers.dll
2f05a2c489c2d30a6cca346d4ce184323d70eb4f5afa6bed34d5800274444e57  managed/System.Collections.Immutable.dll
41b5e1a4c59abdb1ce1467f58c3d9fd06d39dff4fc61d500a2410fece8037f4b  managed/System.Memory.dll
a044d77edb6e8db4053bf67cc671e7687c226c1b9b0963a81ebe359ce79dfdf7  managed/System.Numerics.Vectors.dll
2e180767f1415cb5bbed14450e1d4003cf56a9da6aeaf91ce969a4b9d2a54314  managed/System.Reflection.Metadata.dll
70868cd40021b6df1195ba764a6672d8e19ab58b86a263992986361f316a51ce  managed/System.Runtime.CompilerServices.Unsafe.dll
e1091b3af6cbc71bba27cb5ab0c9bc204f1af128fd3681fe60f6ec4a9d3b5345  managed/System.Text.Encoding.CodePages.dll
1f54718bbab6e7a649e460f5097ed444f33452b1451841f67e2e194641d5fccd  managed/System.Threading.Tasks.Extensions.dll
SUMS
while read -r _ file; do curl -fsSL --retry 5 --retry-all-errors -o "$file" "$from/${file#managed/}"; done < sums
sha256sum -c --quiet sums
# Libraries that only say where something is come first, so that none of them replaces a real one.
pointers=$(find /usr/lib/mono -path '*/Facades/netstandard.dll' | head -1)
[ -n "$pointers" ] || { echo "there is no netstandard.dll"; exit 1; }
cp --update=none "$(dirname "$pointers")"/*.dll managed/
for library in mscorlib System System.Core System.Xml System.Xml.Linq System.Numerics System.Configuration System.Security Mono.Security System.Runtime.Serialization; do
  cp "$(find /usr/lib/mono/4.5 /usr/lib/mono/gac -name $library.dll | head -1)" managed/
done
# A program that uses it, for what is compiled the way it runs.
cat > program.cs <<'PROGRAM'
using System.IO;
using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp;
static class Program {
    static int Main() {
        var tree = CSharpSyntaxTree.ParseText("class A { int f(int n) { return n < 2 ? n : f(n - 1) + f(n - 2); } }");
        var made = CSharpCompilation.Create("a", new[] { tree }, new[] { MetadataReference.CreateFromFile(typeof(object).Assembly.Location) }, new CSharpCompilationOptions(OutputKind.DynamicallyLinkedLibrary));
        using (var to = new MemoryStream()) return made.Emit(to).Success ? 0 : 1;
    }
}
PROGRAM
mcs -nologo -r:managed/Microsoft.CodeAnalysis.dll -r:managed/Microsoft.CodeAnalysis.CSharp.dll -r:managed/System.Collections.Immutable.dll -r:managed/netstandard.dll -out:program.exe program.cs
cp program.exe managed/program.dll
printf 'x\0mono_jit_init_version\0mono_runtime_invoke\0' > player.dll

# Every second, where its memory is. The last picture is told, by what each part of it is.
picture() {
  local id
  while sleep 1; do
    id=$(ps -eo rss=,pid=,args= | grep 'managed player.dll store$' | sort -n | tail -1 | awk '{print $2}')
    [ -n "$id" ] && cat "/proc/$id/smaps" > smaps.now 2> /dev/null && [ -s smaps.now ] && mv smaps.now smaps
  done
}
picture &
watcher=$!
code=0
timeout 600 "$@" managed player.dll store > log 2>&1 || code=$?
kill $watcher
awk '/^[0-9a-f]+-[0-9a-f]+ /{name = $6 ? $6 : "nameless"; sub(".*/", "", name); from = $1}
     /^Rss:/{sum[name] += $2; all += $2; if ($2 > 6000) large = large sprintf("  %s %s %d KB\n", from, name, $2)}
     END{printf "memory: %d MB in all\n", all / 1024; for (name in sum) if (sum[name] > 1500) printf "  %s %d KB\n", name, sum[name] | "sort -k2 -nr"; close("sort -k2 -nr"); printf "%s", large}' smaps || true
echo "ended with $code: $(tail -1 store/verdict)"
grep -v '^not needed' store/verdict | cut -c1-300 | sed -n 1,60p
[ $code -le 1 ] && tail -1 store/verdict | grep -q 'MB at most$' || { tail -40 log; exit 1; }
[ "$(head -1 store/verdict)" = "$([ $code = 0 ] && echo yes || echo no)" ]

timeout -s KILL 2 "$@" managed player.dll broken > log 2>&1 || true
echo "broken off: $(head -2 broken/verdict | tr '\n' ' ')"
[ "$(head -1 broken/verdict)" = no ]
grep -q '^not finished: ' broken/verdict
[ ! -e broken/code ]
