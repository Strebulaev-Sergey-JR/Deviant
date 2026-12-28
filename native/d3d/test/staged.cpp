// A game that loads hands over hundreds of megabytes without showing a picture, from one thread or from
// several. What waits in memory for the chip stays bounded meanwhile, and every pixel arrives.
#include "check.h"

namespace {

constexpr UINT SIDE = 1024;
constexpr uint64_t ONE = uint64_t(SIDE) * SIDE * 4;

std::vector<uint32_t> pattern(uint32_t which) {
    std::vector<uint32_t> out(SIDE * SIDE);
    for (UINT y = 0; y < SIDE; y++)
        for (UINT x = 0; x < SIDE; x++) out[y * SIDE + x] = (which * 0x01030507u) ^ (x << 12 | y);
    return out;
}

struct Made {
    P<ID3D11Texture2D> texture;
    uint32_t which = 0;
};

// Any thread. Without [which] it is empty, for the context to fill.
Made make(uint32_t which, bool filled, D3D11_USAGE usage = D3D11_USAGE_DEFAULT) {
    Made made;
    made.which = which;
    std::vector<uint32_t> texels = filled ? pattern(which) : std::vector<uint32_t>();
    D3D11_SUBRESOURCE_DATA from = {texels.data(), SIDE * 4, 0};
    D3D11_TEXTURE2D_DESC d = {SIDE, SIDE, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, usage, D3D11_BIND_SHADER_RESOURCE,
                              usage == D3D11_USAGE_DYNAMIC ? UINT(D3D11_CPU_ACCESS_WRITE) : 0, 0};
    if (FAILED(device->CreateTexture2D(&d, filled ? &from : nullptr, &made.texture))) made.texture = P<ID3D11Texture2D>();
    return made;
}

void arrived(const Made& made, const char* when) {
    if (!made.texture) {
        FAIL("%s: no texture %u", when, made.which);
        return;
    }
    const Picture p = look(made.texture);
    if (p.width != SIDE) return;
    const std::vector<uint32_t> want = pattern(made.which);
    for (UINT y = 0; y < SIDE; y++)
        if (memcmp(&p.bytes[size_t(y) * p.pitch], &want[size_t(y) * SIDE], SIDE * 4)) {
            FAIL("%s: texture %u differs in row %u", when, made.which, y);
            return;
        }
}

struct Loader {
    uint32_t first = 0;
    std::vector<Made> made;
};

DWORD WINAPI load(void* given) {
    Loader& loader = *static_cast<Loader*>(given);
    for (uint32_t i = 0; i < 6; i++) loader.made.push_back(make(loader.first + i, true));
    return 0;
}

}  // namespace

TEST(staged_without_pictures) {
    // Only Deviant's own tells what it stages.
    using Told = void(WINAPI*)(uint64_t*, uint64_t*, BOOL);
    const auto told = reinterpret_cast<Told>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("d3d11.dll"), "GameDeckStaging")));
    // GameDeckVideoMemory is there as long as it is our library: then the other has to be there too.
    CHECK(told || !GetProcAddress(GetModuleHandleA("d3d11.dll"), "GameDeckVideoMemory"));
    uint64_t most = 0, cap = 0;
    // What earlier tests have left goes first.
    context->Flush();
    look(target(4, 4).texture);
    if (told) told(&most, &cap, TRUE);

    std::vector<Made> handed;
    for (uint32_t i = 0; i < 32; i++) handed.push_back(make(i + 1, true));

    std::vector<Loader> loaders(4);
    std::vector<HANDLE> threads;
    for (uint32_t i = 0; i < 4; i++) {
        loaders[i].first = 100 + 10 * i;
        if (HANDLE thread = CreateThread(nullptr, 0, load, &loaders[i], 0, nullptr)) threads.push_back(thread);
    }
    CHECK(threads.size() == 4);
    for (HANDLE thread : threads) {
        WaitForSingleObject(thread, INFINITE);
        CloseHandle(thread);
    }

    // The same through the context: written anew, and mapped.
    for (Made& made : handed) {
        if (!made.texture) continue;
        made.which += 200;
        context->UpdateSubresource(made.texture, 0, nullptr, pattern(made.which).data(), SIDE * 4, 0);
    }
    Made mapped = make(0, false, D3D11_USAGE_DYNAMIC);
    CHECK(mapped.texture);
    for (uint32_t i = 0; mapped.texture && i < 48; i++) {
        D3D11_MAPPED_SUBRESOURCE to;
        OK(context->Map(mapped.texture, 0, D3D11_MAP_WRITE_DISCARD, 0, &to));
        mapped.which = 300 + i;
        const std::vector<uint32_t> texels = pattern(mapped.which);
        for (UINT y = 0; y < SIDE; y++) memcpy(static_cast<uint8_t*>(to.pData) + size_t(y) * to.RowPitch, &texels[size_t(y) * SIDE], SIDE * 4);
        context->Unmap(mapped.texture, 0);
    }

    if (told) {
        told(&most, &cap, FALSE);
        // One texture beyond it, and the block that small things were going into.
        if (most > cap + ONE + (4 << 20)) FAIL("%llu MB staged, to be kept below %llu", static_cast<unsigned long long>(most >> 20), static_cast<unsigned long long>(cap >> 20));
    }

    for (const Made& made : handed) arrived(made, "written anew");
    for (const Loader& loader : loaders)
        for (const Made& made : loader.made) arrived(made, "from a thread");
    // What is mapped cannot be copied from: by way of another.
    if (mapped.texture) {
        Made copy = make(mapped.which, false);
        if (copy.texture) context->CopyResource(copy.texture, mapped.texture);
        arrived(copy, "mapped");
    }
}
