// What a game expects of the objects themselves: that the same one is always the same, that it is gone when
// nobody holds it, and that it keeps what it is given to keep.
#include "nine.h"

namespace {

// An object of the game's own.
class Token final : public IUnknown {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        *out = iid == __uuidof(IUnknown) ? this : nullptr;
        if (*out) AddRef();
        return *out ? S_OK : E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++held; }
    ULONG STDMETHODCALLTYPE Release() override { return --held; }
    ULONG held = 1;
};

template <class T>
ULONG holders(T* object) {
    object->AddRef();
    return object->Release();
}
template <class T>
P<IUnknown> itself(T* object) {
    P<IUnknown> it;
    if (FAILED(object->QueryInterface(__uuidof(IUnknown), reinterpret_cast<void**>(&it)))) FAIL("an object is none");
    return it;
}

constexpr GUID NAME = {0x6d3a1c52, 0x1f7e, 0x4b0a, {0x9c, 0x11, 0x3e, 0x52, 0x77, 0x90, 0xab, 0x04}};

}  // namespace

TEST(the_same_object) {
    auto t = target();
    P<ID3D11Device> owner;
    t.view->GetDevice(&owner);
    CHECK(owner == device);
    CHECK(itself(owner.operator->()) == itself(device));
    P<ID3D11Resource> resource;
    t.view->GetResource(&resource);
    CHECK(resource == static_cast<ID3D11Resource*>(t.texture));
    P<ID3D11DeviceContext> immediate;
    device->GetImmediateContext(&immediate);
    CHECK(immediate == context);
    drawInto(t);
    P<ID3D11RenderTargetView> bound;
    context->OMGetRenderTargets(1, &bound, nullptr);
    CHECK(bound == t.view);
    P<ID3D11Texture2D> again;
    OK(resource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&again)));
    CHECK(again == t.texture);
    P<ID3D11Buffer> other;
    CHECK(resource->QueryInterface(__uuidof(ID3D11Buffer), reinterpret_cast<void**>(&other)) == E_NOINTERFACE);
    CHECK(!other);
}

TEST(held_and_let_go) {
    auto t = target();
    const ULONG before = holders(t.texture.operator->());
    P<ID3D11Texture2D> more = t.texture;
    CHECK(holders(t.texture.operator->()) == before + 1);
    more = {};
    CHECK(holders(t.texture.operator->()) == before);
    // What is bound stays there for the chip, though the game holds it no more.
    const float white[] = {1, 1, 1, 1};
    auto numbers = buffer(white, sizeof white, D3D11_BIND_CONSTANT_BUFFER);
    auto vs = vertexShader("float4 vs(uint i : SV_VertexID) : SV_Position { return float4(i == 1 ? 3 : -1, i == 2 ? -3 : 1, 0.5, 1); }");
    auto ps = pixelShader("cbuffer b : register(b0) { float4 c; }; float4 ps() : SV_Target { return c; }");
    drawInto(t);
    clear(t, 0, 0, 0, 1);
    context->VSSetShader(vs, nullptr, 0);
    context->PSSetShader(ps, nullptr, 0);
    ID3D11Buffer* bound = numbers;
    context->PSSetConstantBuffers(0, 1, &bound);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    vs = {};
    ps = {};
    numbers = {};
    // Others in the place of those that are gone.
    const float black[] = {0, 0, 0, 0};
    auto others = buffer(black, sizeof black, D3D11_BIND_CONSTANT_BUFFER);
    context->Draw(3, 0);
    PIXEL(look(t.texture), 9, 9, 255, 255, 255, 255);
}

TEST(kept_with_an_object) {
    Token token;
    auto t = target();
    OK(t.texture->SetPrivateDataInterface(NAME, &token));
    CHECK(token.held == 2);
    IUnknown* back = nullptr;
    UINT size = sizeof back;
    OK(t.texture->GetPrivateData(NAME, &size, &back));
    CHECK(back == &token && size == sizeof back && token.held == 3);
    if (back) back->Release();
    // A name keeps one thing only.
    const uint32_t number = 7;
    OK(t.texture->SetPrivateData(NAME, sizeof number, &number));
    CHECK(token.held == 1);
    uint32_t read = 0;
    size = sizeof read;
    OK(t.texture->GetPrivateData(NAME, &size, &read));
    CHECK(read == 7 && size == sizeof read);
    OK(t.texture->SetPrivateDataInterface(NAME, &token));
    CHECK(token.held == 2);
    context->ClearState();
    t = {};
    context->Flush();
    CHECK(token.held == 1);
}

// The first writing goes a shorter way for small buffers, and must not be mixed up with the others.
TEST(small_numbers_written_in_every_way) {
    const uint32_t first[] = {1, 2, 3, 4}, second[] = {5, 6, 7, 8};
    auto numbers = buffer(first, sizeof first, D3D11_BIND_VERTEX_BUFFER, D3D11_USAGE_DYNAMIC);
    D3D11_MAPPED_SUBRESOURCE m;
    CHECK(contents<uint32_t>(numbers) == std::vector<uint32_t>(first, first + 4));
    OK(context->Map(numbers, 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
    memcpy(m.pData, second, sizeof second);
    context->Unmap(numbers, 0);
    OK(context->Map(numbers, 0, D3D11_MAP_WRITE_NO_OVERWRITE, 0, &m));
    static_cast<uint32_t*>(m.pData)[3] = 9;
    context->Unmap(numbers, 0);
    CHECK(contents<uint32_t>(numbers) == (std::vector<uint32_t>{5, 6, 7, 9}));
    // The same through a context that only records.
    P<ID3D11DeviceContext> late;
    OK(device->CreateDeferredContext(0, &late));
    OK(late->Map(numbers, 0, D3D11_MAP_WRITE_DISCARD, 0, &m));
    memcpy(m.pData, first, sizeof first);
    late->Unmap(numbers, 0);
    P<ID3D11CommandList> list;
    OK(late->FinishCommandList(FALSE, &list));
    CHECK(contents<uint32_t>(numbers) == (std::vector<uint32_t>{5, 6, 7, 9}));
    context->ExecuteCommandList(list, FALSE);
    CHECK(contents<uint32_t>(numbers) == std::vector<uint32_t>(first, first + 4));
}

TEST(nine_objects) {
    IDirect3DDevice9* d = nine();
    if (!d) return;
    P<IDirect3DTexture9> t;
    OK(d->CreateTexture(16, 16, 2, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t, nullptr));
    P<IDirect3DDevice9> owner;
    OK(t->GetDevice(&owner));
    CHECK(owner == d);
    // The surfaces of a texture are counted together with it.
    P<IDirect3DSurface9> level, again;
    OK(t->GetSurfaceLevel(1, &level));
    OK(t->GetSurfaceLevel(1, &again));
    CHECK(level == again);
    CHECK(holders(t.operator->()) == 3 && holders(level.operator->()) == 3);
    again = {};
    P<IUnknown> whole;
    OK(level->GetContainer(__uuidof(IDirect3DTexture9), reinterpret_cast<void**>(&whole)));
    CHECK(whole == static_cast<IUnknown*>(t));
    whole = {};
    // The texture is there for as long as one of its surfaces is.
    t = {};
    D3DSURFACE_DESC s;
    OK(level->GetDesc(&s));
    CHECK(s.Width == 8 && s.Height == 8);

    Token token;
    OK(level->SetPrivateData(NAME, &token, sizeof(IUnknown*), D3DSPD_IUNKNOWN));
    CHECK(token.held == 2);
    IUnknown* back = nullptr;
    DWORD size = sizeof back;
    OK(level->GetPrivateData(NAME, &back, &size));
    CHECK(back == &token && token.held == 3);
    if (back) back->Release();
    OK(level->FreePrivateData(NAME));
    CHECK(token.held == 1);
    CHECK(level->GetPrivateData(NAME, &back, &size) == D3DERR_NOTFOUND);
    OK(level->SetPrivateData(NAME, &token, sizeof(IUnknown*), D3DSPD_IUNKNOWN));
    level = {};
    CHECK(token.held == 1);
}
