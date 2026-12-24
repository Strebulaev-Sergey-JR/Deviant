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
# ARM64EC calls itself x86-64, but its compiler has neither x86 assembly nor x86 intrinsics: each
# use gets the plain C++ that other processors would.
patch("src/util/util_bit.h", "#ifndef _MSC_VER\n#if", "#ifdef __arm64ec__\n#elif !defined(_MSC_VER)\n#if")
patch("src/util/util_bit.h", "    #elif defined(__GNUC__) || defined(__clang__)\n    uint32_t res;",
      "    #elif (defined(__GNUC__) || defined(__clang__)) && !defined(__arm64ec__)\n    uint32_t res;")
patch("src/util/util_bit.h", "    #if defined(__GNUC__) || defined(__clang__) || defined(_MSC_VER)\n    auto ai",
      "    #if !defined(__arm64ec__)\n    auto ai")
patch("src/util/util_vector.h", "    __m128 value = _mm_load_ps(a.data);\n",
      "#ifdef __arm64ec__\n"
      "    for (uint32_t i = 0; i < 4; i++)\n"
      "      result.data[i] = a.data[i] == a.data[i] ? a.data[i] : 0.0f;\n"
      "#else\n"
      "    __m128 value = _mm_load_ps(a.data);\n")
patch("src/util/util_vector.h", "    _mm_store_ps(result.data, value);\n",
      "    _mm_store_ps(result.data, value);\n#endif\n")
patch("src/util/sync/sync_spinlock.h", "        _mm_pause();\n",
      "#ifdef __arm64ec__\n        __asm__ __volatile__(\"yield\");\n#else\n"
      "        _mm_pause();\n#endif\n")
# Today's MinGW headers have what this one had to declare itself.
patch("src/d3d9/d3d9_include.h",
      "typedef struct _D3DDEVINFO_RESOURCEMANAGER\n{\n  char dummy;\n} "
      "D3DDEVINFO_RESOURCEMANAGER, * LPD3DDEVINFO_RESOURCEMANAGER;\n", "")
patch("src/d3d10/d3d10_interfaces.h",
      "__CRT_UUID_DECL(ID3D10StateBlock, 0x0803425a,0x57f5,0x4dd6,0x94,0x65,0xa8,0x75,0x70,0x83,0x4a,0x08);\n",
      "")
# Creating the device fails as a whole over one feature the driver lacks, so none of those are
# asked for, and the log says which were left out.
patch("src/dxvk/dxvk_adapter.cpp", "    VkDeviceCreateInfo info;\n", """    auto keep = [] (const char* what, auto& wanted, const auto& have, size_t header) {
      auto w = reinterpret_cast<VkBool32*>(reinterpret_cast<char*>(&wanted) + header);
      auto h = reinterpret_cast<const VkBool32*>(reinterpret_cast<const char*>(&have) + header);

      for (size_t i = 0; i < (sizeof(wanted) - header) / sizeof(VkBool32); i++) {
        if (w[i] && !h[i]) {
          Logger::warn(str::format("DxvkAdapter: not in the driver, left out: ", what, " #", i));
          w[i] = VK_FALSE;
        }
      }
    };

    keep("core", enabledFeatures.core.features, m_deviceFeatures.core.features, 0);
""" + "".join(
    f'    keep("{name}", enabledFeatures.{name}, m_deviceFeatures.{name}, sizeof(VkBaseOutStructure));\n'
    for name in ("shaderDrawParameters", "ext4444Formats", "extCustomBorderColor", "extDepthClipEnable",
                 "extExtendedDynamicState", "extHostQueryReset", "extMemoryPriority",
                 "extNonSeamlessCubeMap", "extRobustness2", "extShaderDemoteToHelperInvocation",
                 "extTransformFeedback", "extVertexAttributeDivisor", "khrBufferDeviceAddress",
                 "khrTimelineSemaphore")) + """
    VkDeviceCreateInfo info;
""")
patch("src/dxvk/dxvk_adapter.cpp",
      "    if (vr != VK_SUCCESS)\n      throw DxvkError(\"DxvkAdapter: Failed to create device\");",
      "    if (vr != VK_SUCCESS)\n"
      "      throw DxvkError(str::format(\"DxvkAdapter: Failed to create device: \", int32_t(vr)));")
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
  # DXVK 1.10.3 relies on headers that newer compilers no longer include for it.
  cat > "cross-$architecture.txt" <<CROSS
[binaries]
c = '$triple-clang'
cpp = '$triple-clang++'
ar = '$triple-ar'
strip = '$triple-strip'
windres = '$triple-windres'
[built-in options]
c_args = [${list%,}]
cpp_args = [${list%,}, '-include', 'algorithm', '-include', 'cstdint']
[host_machine]
system = 'windows'
cpu_family = '$family'
cpu = '$family'
endian = 'little'
CROSS
  meson setup "build-$architecture" --cross-file "cross-$architecture.txt" --buildtype release
  # Only what the app puts in place: d3d10.dll itself is Windows' own on top of d3d10core.
  local libraries=(src/dxgi/dxgi.dll src/d3d9/d3d9.dll src/d3d10/d3d10core.dll src/d3d11/d3d11.dll)
  ninja -C "build-$architecture" "${libraries[@]}"
  mkdir -p "$out/lib/wine/dxvk-legacy/$folder"
  local library
  for library in "${libraries[@]}"; do
    llvm-strip -o "$out/lib/wine/dxvk-legacy/$folder/${library##*/}" "build-$architecture/$library"
  done
}

build arm64ec arm64ec-w64-mingw32 aarch64 aarch64-windows arm64ec "" "-march=armv8-a"
build i386 i686-w64-mingw32 x86 i386-windows i386 "@" "-march=nocona -mfpmath=sse -mstackrealign"
ls -lR "$out/lib/wine/dxvk-legacy"
