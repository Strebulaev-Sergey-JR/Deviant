#!/usr/bin/env bash
# Builds DXVK 2.7.1 for graphics chips that DXVK 3 cannot drive: Adreno 6xx has neither 8-bit
# storage nor, on the weakest, several viewports. This version asks for no 8-bit storage and
# prepares shaders while a game loads. Usage: dxvk-legacy.sh OUTPUT_FOLDER
set -euo pipefail

TOOLCHAIN=llvm-mingw-20260721-ucrt-ubuntu-22.04-x86_64
TOOLCHAIN_SHA256=4a9fd7ac5bda8a0a514f33c4ad7864a76e58c56ed958be18221c5ca0ac0a2b10
DXVK_COMMIT=c3dd74be6baec53786d4e064a572185b70347a17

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
git submodule update -q --init --recursive --depth 1

python3 - <<'PY'
def patch(path, old, new):
    text = open(path).read()
    assert text.count(old) == 1, (path, old)
    open(path, "w").write(text.replace(old, new))

# Several viewports are asked for only where the chip has them; elsewhere only the first is used.
patch("src/dxvk/dxvk_device_info.cpp", "ENABLE_FEATURE(core.features, multiViewport, true)",
      "ENABLE_FEATURE(core.features, multiViewport, false)")
patch("src/dxvk/dxvk_context.cpp",
      "    for (uint32_t i = 0; i < viewportCount; i++) {\n      m_state.vp.viewports[i] = viewports[i].viewport;",
      "    viewportCount = std::min(viewportCount,\n"
      "      m_device->properties().core.properties.limits.maxViewports);\n\n"
      "    for (uint32_t i = 0; i < viewportCount; i++) {\n      m_state.vp.viewports[i] = viewports[i].viewport;")
# The newer C++ library does not take a key made of nothing.
patch("src/dxvk/dxvk_pipemanager.cpp", "      std::tuple(),\n", "      std::tuple(DxvkShaderPipelineLibraryKey()),\n")
# A phone with 4 GB cannot hold the textures of a PC game. With GAMEDECK_TEXTURE_SKIP=1 or 2 a large
# texture that is only ever sampled loses that many of its largest mips, each three quarters of what
# was left. The game goes on numbering mips as before and is told the size it asked for.
def patch_in(path, function, old, new):
    text = open(path).read()
    start = text.index(function)
    assert old in text[start:], (path, function, old)
    at = text.index(old, start)
    open(path, "w").write(text[:at] + new + text[at + len(old):])

header = "src/d3d11/d3d11_texture.h"
patch(header, "      return m_desc.ArraySize * m_desc.MipLevels;\n    }\n",
      """      return m_desc.ArraySize * m_desc.MipLevels;
    }

    void DropLargestMips(UINT Count, UINT FullWidth, UINT FullHeight) {
      m_dropped = Count;
      m_fullWidth = FullWidth;
      m_fullHeight = FullHeight;
    }

    UINT DroppedMips() const {
      return m_dropped;
    }

    // Turns the game's number of a subresource into the image's own; false for what was left out.
    bool Kept(UINT& Subresource) const {
      if (!m_dropped)
        return true;

      UINT mip = Subresource % (m_desc.MipLevels + m_dropped);
      UINT layer = Subresource / (m_desc.MipLevels + m_dropped);

      if (mip < m_dropped)
        return false;

      Subresource = layer * m_desc.MipLevels + mip - m_dropped;
      return true;
    }

    template<typename T>
    void FullSize(T* pDesc) const {
      if (m_dropped) {
        pDesc->Width = m_fullWidth;
        pDesc->Height = m_fullHeight;
        pDesc->MipLevels += m_dropped;
      }
    }
""")
patch(header, "    D3D11_COMMON_TEXTURE_DESC     m_desc;\n",
      """    D3D11_COMMON_TEXTURE_DESC     m_desc;
    UINT                          m_dropped = 0;
    UINT                          m_fullWidth = 0;
    UINT                          m_fullHeight = 0;
""")
for function, last in (("D3D11Texture2D::GetDesc(", "MiscFlags      = m_texture.Desc()->MiscFlags;\n"),
                       ("D3D11Texture2D::GetDesc1(", "TextureLayout  = m_texture.Desc()->TextureLayout;\n")):
    patch_in("src/d3d11/d3d11_texture.cpp", function, last, last + "    m_texture.FullSize(pDesc);\n")

patch("src/d3d11/d3d11_device.cpp", "#include <cstring>\n",
      "#include <cstring>\n#include <atomic>\n#include <vector>\n\n#include \"../util/util_env.h\"\n")
patch_in("src/d3d11/d3d11_device.cpp", "D3D11Device::CreateTexture2DBase(",
         """      Com<D3D11Texture2D> texture = new D3D11Texture2D(this, &desc, nullptr, nullptr);
      m_initializer->InitTexture(texture->GetCommonTexture(), pInitialData);
""", """      static const std::string asked = env::getEnvVar("GAMEDECK_TEXTURE_SKIP");
      static const UINT skip = asked == "2" ? 2 : asked == "1" ? 1 : 0;
      bool blocks = (desc.Format >= DXGI_FORMAT_BC1_TYPELESS && desc.Format <= DXGI_FORMAT_BC5_SNORM)
                 || (desc.Format >= DXGI_FORMAT_BC6H_TYPELESS && desc.Format <= DXGI_FORMAT_BC7_UNORM_SRGB);
      bool fits = (desc.Usage == D3D11_USAGE_DEFAULT || desc.Usage == D3D11_USAGE_IMMUTABLE)
        && desc.BindFlags == D3D11_BIND_SHADER_RESOURCE
        && !desc.CPUAccessFlags && desc.SampleDesc.Count == 1
        && !(desc.MiscFlags & ~D3D11_RESOURCE_MISC_TEXTURECUBE)
        ;

      // As many as asked, but a texture keeps a mip, a useful size and whole blocks.
      UINT drop = 0;
      while (fits && drop < skip
          && desc.MipLevels > drop + 1
          && std::max(desc.Width, desc.Height) >> drop >= 512
          && std::min(desc.Width, desc.Height) >> drop >= 8
          && (!blocks || (desc.Width % (8u << drop) == 0 && desc.Height % (8u << drop) == 0)))
        drop++;

      D3D11_COMMON_TEXTURE_DESC full = desc;
      std::vector<D3D11_SUBRESOURCE_DATA> data;

      if (drop) {
        desc.Width >>= drop;
        desc.Height >>= drop;
        desc.MipLevels -= drop;

        if (pInitialData) {
          for (UINT layer = 0; layer < full.ArraySize; layer++) {
            for (UINT mip = drop; mip < full.MipLevels; mip++)
              data.push_back(pInitialData[layer * full.MipLevels + mip]);
          }
          pInitialData = data.data();
        }

        static std::atomic<bool> said = { false };
        if (!said.exchange(true))
          Logger::info("GameDeck: large textures are loaded smaller");
      }

      Com<D3D11Texture2D> texture = new D3D11Texture2D(this, &desc, nullptr, nullptr);
      if (drop)
        texture->GetCommonTexture()->DropLargestMips(drop, full.Width, full.Height);
      m_initializer->InitTexture(texture->GetCommonTexture(), pInitialData);
""")
# The mips of views, copies and updates arrive in the game's numbering.
patch_in("src/d3d11/d3d11_device.cpp", "D3D11Device::CreateShaderResourceViewBase(",
         "      desc = *pDesc;\n", """      desc = *pDesc;

      auto texture = GetCommonTexture(pResource);
      if (texture && texture->DroppedMips()) {
        // All kinds of two-dimensional view begin with these two numbers.
        UINT dropped = texture->DroppedMips();

        if (desc.Texture2D.MostDetailedMip >= dropped) {
          desc.Texture2D.MostDetailedMip -= dropped;
        } else {
          UINT lost = dropped - desc.Texture2D.MostDetailedMip;
          desc.Texture2D.MostDetailedMip = 0;

          if (desc.Texture2D.MipLevels != UINT(-1))
            desc.Texture2D.MipLevels = desc.Texture2D.MipLevels > lost ? desc.Texture2D.MipLevels - lost : 1;
        }
      }
""")
context = "src/d3d11/d3d11_context.cpp"
patch_in(context, "D3D11CommonContext<ContextType>::CopySubresourceRegionBase(",
         "      if (DstSubresource >= dstTexture->CountSubresources()\n",
         """      if (!dstTexture->Kept(DstSubresource) || !srcTexture->Kept(SrcSubresource))
        return;

      if (DstSubresource >= dstTexture->CountSubresources()
""")
patch_in(context, "D3D11CommonContext<ContextType>::CopyResource(",
         "      auto srcDesc = srcTexture->Desc();\n",
         """      auto srcDesc = srcTexture->Desc();

      if (dstTexture->DroppedMips() || srcTexture->DroppedMips()) {
        UINT mips = dstDesc->MipLevels + dstTexture->DroppedMips();

        if (dstDesc->ArraySize != srcDesc->ArraySize
         || mips != srcDesc->MipLevels + srcTexture->DroppedMips())
          return;

        for (UINT i = 0; i < mips * dstDesc->ArraySize; i++)
          CopySubresourceRegion1(pDstResource, i, 0, 0, 0, pSrcResource, i, nullptr, 0);
        return;
      }
""")
patch_in(context, "void D3D11CommonContext<ContextType>::UpdateTexture(",
         "    if (DstSubresource >= pDstTexture->CountSubresources())\n",
         """    if (!pDstTexture->Kept(DstSubresource))
      return;

    if (DstSubresource >= pDstTexture->CountSubresources())
""")
PY

build() {
  local architecture=$1 triple=$2 family=$3 folder=$4 flags=$5 lto=$6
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
# Newer C++ libraries no longer bring this header along with others.
cpp_args = [$list'-include','algorithm']
[properties]
needs_exe_wrapper = true
[host_machine]
system = 'windows'
cpu_family = '$family'
cpu = '$family'
endian = 'little'
CROSS
  meson setup "build-$architecture" --cross-file "cross-$architecture.txt" --buildtype release $lto
  # Only what the app puts in place: d3d10.dll itself is Windows' own on top of d3d10core.
  local libraries=(src/dxgi/dxgi.dll src/d3d8/d3d8.dll src/d3d9/d3d9.dll src/d3d10/d3d10core.dll src/d3d11/d3d11.dll)
  ninja -k 0 -C "build-$architecture" "${libraries[@]}"
  mkdir -p "$out/lib/wine/dxvk-legacy/$folder"
  local library
  for library in "${libraries[@]}"; do
    llvm-strip -o "$out/lib/wine/dxvk-legacy/$folder/${library##*/}" "build-$architecture/$library"
  done
}

# The linker does not find the libraries' own ARM64EC functions once it optimises the whole.
build arm64ec arm64ec-w64-mingw32 aarch64 aarch64-windows "-march=armv8-a" ""
build i386 i686-w64-mingw32 x86 i386-windows "-march=nocona -mfpmath=sse -mstackrealign" "-Db_lto=true -Db_lto_mode=thin"
ls -lR "$out/lib/wine/dxvk-legacy"
