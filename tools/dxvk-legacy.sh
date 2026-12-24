#!/usr/bin/env bash
# Builds DXVK 1.10.3 for graphics chips that DXVK 3 cannot drive: Adreno 6xx has neither 8-bit
# storage nor, on the weakest, several viewports. Usage: dxvk-legacy.sh OUTPUT_FOLDER
set -euo pipefail

TOOLCHAIN=llvm-mingw-20260721-ucrt-ubuntu-22.04-x86_64
TOOLCHAIN_SHA256=4a9fd7ac5bda8a0a514f33c4ad7864a76e58c56ed958be18221c5ca0ac0a2b10
DXVK_COMMIT=e4fd5e9e8d335e8a2c0814829207cbd421f7e40e

out=$(realpath -m "$1")
work=$(mktemp -d)
cd "$work"
curl -fsSL -o toolchain.tar.xz \
  "https://github.com/mstorsjo/llvm-mingw/releases/download/20260721/$TOOLCHAIN.tar.xz"
echo "$TOOLCHAIN_SHA256  toolchain.tar.xz" | sha256sum -c -
tar -xJf toolchain.tar.xz
export PATH="$work/$TOOLCHAIN/bin:$PATH"

git init -q dxvk
cd dxvk
git fetch -q --depth 1 https://github.com/doitsujin/dxvk "$DXVK_COMMIT"
git checkout -q FETCH_HEAD

python3 - <<'PY'
def patch(path, old, new):
    text = open(path).read()
    assert text.count(old) == 1, (path, old)
    open(path, "w").write(text.replace(old, new))

# Several viewports are asked for only where the chip has them; elsewhere only the first is used.
for path in ("src/d3d9/d3d9_device.cpp", "src/d3d11/d3d11_device.cpp"):
    text = open(path).read()
    lines = [line for line in text.split("\n") if "enabled.core.features.multiViewport" in line]
    assert len(lines) == 1, path
    patch(path, lines[0], lines[0].replace("VK_TRUE", "supported.core.features.multiViewport"))
patch("src/dxvk/dxvk_context.cpp",
      "    if (m_state.gp.state.rs.viewportCount() != viewportCount) {",
      "    viewportCount = std::min(viewportCount,\n"
      "      m_device->properties().core.properties.limits.maxViewports);\n\n"
      "    if (m_state.gp.state.rs.viewportCount() != viewportCount) {")
# ARM64EC calls itself x86-64 but has no x87 control word.
patch("src/d3d9/d3d9_device.cpp", "defined(__x86_64__) || defined(__ia64))",
      "defined(__x86_64__) || defined(__ia64)) && !defined(__arm64ec__)")
# ARM64EC takes the x86 intrinsics from intrin.h, and cannot run x86 assembly.
patch("src/util/util_bit.h", "#ifndef _MSC_VER\n", "#if !defined(_MSC_VER) && !defined(__arm64ec__)\n")
patch("src/util/util_bit.h", "#include <intrin.h>\n",
      "#include <intrin.h>\n#ifdef __arm64ec__\n#include <emmintrin.h>\n#endif\n")
patch("src/util/util_bit.h", "    #elif defined(__GNUC__) || defined(__clang__)\n    uint32_t res;",
      "    #elif (defined(__GNUC__) || defined(__clang__)) && !defined(__arm64ec__)\n    uint32_t res;")
# The import libraries in the source tree are for x86; ours are made below.
patch("meson.build", "if (cpu_family == 'x86_64')\n  dxvk_library_path = meson.source_root() + '/lib'\n"
      "else\n  dxvk_library_path = meson.source_root() + '/lib32'\nendif",
      "dxvk_library_path = meson.source_root() + '/gamedeck/' + cpu_family")
PY

build() {
  local architecture=$1 triple=$2 family=$3 folder=$4 machine=$5 suffix=$6 flags=$7
  mkdir -p "gamedeck/$family"
  printf 'LIBRARY vulkan-1.dll\nEXPORTS\nvkGetInstanceProcAddr%s\nvkGetDeviceProcAddr%s\n' \
    "${suffix:+@8}" "${suffix:+@8}" > "gamedeck/$family/vulkan-1.def"
  # shellcheck disable=SC2086
  llvm-dlltool -m "$machine" ${suffix:+-k} -d "gamedeck/$family/vulkan-1.def" -l "gamedeck/$family/libvulkan-1.a"
  # shellcheck disable=SC2086
  llvm-dlltool -m "$machine" ${suffix:+-k} -d lib32/libd3dcompiler_43.def -l "gamedeck/$family/libd3dcompiler_43.a"
  local list
  list=$(printf "'%s'," $flags)
  cat > "cross-$architecture.txt" <<CROSS
[binaries]
c = '$triple-clang'
cpp = '$triple-clang++'
ar = '$triple-ar'
strip = '$triple-strip'
windres = '$triple-windres'
[built-in options]
c_args = [${list%,}]
cpp_args = [${list%,}]
[host_machine]
system = 'windows'
cpu_family = '$family'
cpu = '$family'
endian = 'little'
CROSS
  meson setup "build-$architecture" --cross-file "cross-$architecture.txt" --buildtype release --strip \
    --prefix "$out" --bindir "lib/wine/dxvk-legacy/$folder" --libdir "lib/wine/dxvk-legacy/$folder"
  ninja -C "build-$architecture"
  meson install -C "build-$architecture" --no-rebuild
  # Only the libraries themselves are wanted, not what programs link against.
  find "$out/lib/wine/dxvk-legacy/$folder" -type f ! -name '*.dll' -delete
}

build arm64ec arm64ec-w64-mingw32 aarch64 aarch64-windows arm64ec "" "-march=armv8-a"
build i386 i686-w64-mingw32 x86 i386-windows i386 "@" "-march=nocona -mfpmath=sse -mstackrealign"
ls -lR "$out/lib/wine/dxvk-legacy"
