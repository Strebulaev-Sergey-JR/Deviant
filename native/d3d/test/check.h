// A small frame for tests that draw and look at what came out.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#undef near
#undef far

#include <d3d11_4.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <utility>
#include <vector>

template <class T>
class P {
public:
    P() = default;
    P(const P& o) : p_(o.p_) {
        if (p_) p_->AddRef();
    }
    P(P&& o) noexcept : p_(std::exchange(o.p_, nullptr)) {}
    ~P() {
        if (p_) p_->Release();
    }
    P& operator=(P o) noexcept {
        std::swap(p_, o.p_);
        return *this;
    }
    T* operator->() const { return p_; }
    operator T*() const { return p_; }
    T** operator&() {
        if (p_) p_->Release();
        p_ = nullptr;
        return &p_;
    }

private:
    T* p_ = nullptr;
};

extern ID3D11Device* device;
extern ID3D11DeviceContext* context;
extern int failures;

void fail(const char* file, int line, const char* format, ...);
#define FAIL(...) fail(__FILE__, __LINE__, __VA_ARGS__)
#define OK(call)                                                                      \
    do {                                                                              \
        HRESULT hr_ = (call);                                                         \
        if (FAILED(hr_)) {                                                            \
            FAIL("%s: %08lx", #call, static_cast<unsigned long>(hr_));                \
            return;                                                                   \
        }                                                                             \
    } while (0)
#define CHECK(condition)                              \
    do {                                              \
        if (!(condition)) FAIL("not so: %s", #condition); \
    } while (0)

struct Test {
    Test(const char* name, void (*run)());
};
#define TEST(name)                        \
    static void name();                   \
    static Test name##_test(#name, name); \
    static void name()

P<ID3DBlob> compile(const char* source, const char* entry, const char* target);
P<ID3D11VertexShader> vertexShader(const char* source, const char* entry = "vs", ID3DBlob** code = nullptr);
P<ID3D11PixelShader> pixelShader(const char* source, const char* entry = "ps");
P<ID3D11ComputeShader> computeShader(const char* source, const char* entry = "cs");

P<ID3D11Buffer> buffer(const void* data, UINT size, UINT bind, D3D11_USAGE usage = D3D11_USAGE_DEFAULT, UINT misc = 0, UINT stride = 0);
template <class T>
P<ID3D11Buffer> buffer(const std::vector<T>& data, UINT bind, D3D11_USAGE usage = D3D11_USAGE_DEFAULT, UINT misc = 0) {
    return buffer(data.data(), UINT(data.size() * sizeof(T)), bind, usage, misc, misc & D3D11_RESOURCE_MISC_BUFFER_STRUCTURED ? sizeof(T) : 0);
}

struct Target {
    P<ID3D11Texture2D> texture;
    P<ID3D11RenderTargetView> view;
    P<ID3D11ShaderResourceView> read;
};
Target target(UINT width = 64, UINT height = 64, DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM, UINT samples = 1);
// Makes it the only thing drawn into, whole.
void drawInto(const Target& t, ID3D11DepthStencilView* depth = nullptr);
void clear(const Target& t, float r, float g, float b, float a);

struct Picture {
    UINT width = 0, height = 0, pitch = 0;
    std::vector<uint8_t> bytes;
    template <class T>
    T at(UINT x, UINT y) const {
        T v;
        memcpy(&v, &bytes[y * pitch + x * sizeof(T)], sizeof v);
        return v;
    }
};
Picture look(ID3D11Texture2D* texture, UINT subresource = 0);
template <class T>
std::vector<T> contents(ID3D11Buffer* b) {
    D3D11_BUFFER_DESC d;
    b->GetDesc(&d);
    std::vector<T> out(d.ByteWidth / sizeof(T));
    D3D11_BUFFER_DESC s = {d.ByteWidth, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0};
    P<ID3D11Buffer> staging;
    if (FAILED(device->CreateBuffer(&s, nullptr, &staging))) return out;
    context->CopyResource(staging, b);
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(context->Map(staging, 0, D3D11_MAP_READ, 0, &m))) return out;
    memcpy(out.data(), m.pData, out.size() * sizeof(T));
    context->Unmap(staging, 0);
    return out;
}

// Whether a pixel of four bytes is this colour, give or take a little.
void expect(const char* file, int line, const Picture& p, UINT x, UINT y, int r, int g, int b, int a, int near = 2);
#define PIXEL(...) expect(__FILE__, __LINE__, __VA_ARGS__)
