#include "island_liquid_glass.h"
#include "renderer.h"
#include <d2d1effectauthor.h>
#include <d2d1effecthelpers.h>
#include <wrl.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <island_liquid_glass_shader.h>

namespace island {
using namespace Microsoft::WRL;

namespace {
// 独立于 crystalId 的全新 GUID，确保与锁定着色器零冲突
constexpr GUID kLiquidGlassEffectId{
    0x7c4e1f92, 0x3b84, 0x4a51, {0x9d, 0x2c, 0x61, 0x8f, 0x45, 0xa3, 0x0e, 0x71}};
constexpr GUID kLiquidGlassShaderId{
    0x29f5c8a4, 0x7e13, 0x4c9b, {0x86, 0x54, 0x1d, 0x90, 0x3b, 0x77, 0xe2, 0x4a}};
} // namespace

class IslandLiquidGlassEffect final : public RuntimeClass<
    RuntimeClassFlags<ClassicCom>,
    ID2D1EffectImpl,
    ChainInterfaces<ID2D1DrawTransform, ID2D1Transform, ID2D1TransformNode>> {
    ComPtr<ID2D1DrawInfo> info_;
    IslandLiquidGlassParams params_{};

public:
    static HRESULT CALLBACK create(IUnknown** output) {
        auto instance = Make<IslandLiquidGlassEffect>();
        if (!instance) return E_OUTOFMEMORY;
        *output = static_cast<ID2D1EffectImpl*>(instance.Detach());
        return S_OK;
    }

    static HRESULT CALLBACK setParams(IUnknown* effect, const BYTE* bytes, UINT32 size) {
        if (!bytes || size != sizeof(IslandLiquidGlassParams)) return E_INVALIDARG;
        auto* self = static_cast<IslandLiquidGlassEffect*>(static_cast<ID2D1EffectImpl*>(effect));
        std::memcpy(&self->params_, bytes, size);
        return S_OK;
    }

    static HRESULT CALLBACK getParams(const IUnknown* effect, BYTE* bytes, UINT32 size, UINT32* actual) {
        if (actual) *actual = sizeof(IslandLiquidGlassParams);
        if (!bytes) return S_OK;
        if (size < sizeof(IslandLiquidGlassParams)) return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        const auto* self = static_cast<const IslandLiquidGlassEffect*>(static_cast<const ID2D1EffectImpl*>(effect));
        std::memcpy(bytes, &self->params_, sizeof(IslandLiquidGlassParams));
        return S_OK;
    }

    IFACEMETHODIMP Initialize(ID2D1EffectContext* context, ID2D1TransformGraph* graph) override {
        const HRESULT hr = context->LoadPixelShader(
            kLiquidGlassShaderId, islandLiquidGlassShader, sizeof(islandLiquidGlassShader));
        return FAILED(hr) ? hr : graph->SetSingleTransformNode(this);
    }

    IFACEMETHODIMP PrepareForRender(D2D1_CHANGE_TYPE) override {
        return info_->SetPixelShaderConstantBuffer(
            reinterpret_cast<const BYTE*>(&params_), sizeof(params_));
    }

    IFACEMETHODIMP SetGraph(ID2D1TransformGraph*) override { return E_NOTIMPL; }

    IFACEMETHODIMP SetDrawInfo(ID2D1DrawInfo* drawInfo) override {
        info_ = drawInfo;
        return info_->SetPixelShader(kLiquidGlassShaderId);
    }

    IFACEMETHODIMP_(UINT32) GetInputCount() const override { return 2; }

    IFACEMETHODIMP MapOutputRectToInputRects(const D2D1_RECT_L* output, D2D1_RECT_L* inputs, UINT32 count) const override {
        if (count != 2 || !output || !inputs) return E_INVALIDARG;
        // 为边缘折射偏移预留采样余量（像素），避免透镜边缘采到边界外
        const LONG pad = static_cast<LONG>(std::ceil(36.f * std::max(1.f, params_.scale)));
        const D2D1_RECT_L expanded{
            output->left - pad,
            output->top - pad,
            output->right + pad,
            output->bottom + pad,
        };
        inputs[0] = expanded;
        inputs[1] = expanded;
        return S_OK;
    }

    IFACEMETHODIMP MapInputRectsToOutputRect(const D2D1_RECT_L* inputs, const D2D1_RECT_L*, UINT32 count,
                                             D2D1_RECT_L* output, D2D1_RECT_L* opaque) override {
        if (count != 2 || !inputs || !output || !opaque) return E_INVALIDARG;
        *output = inputs[0];
        *opaque = {};
        return S_OK;
    }

    IFACEMETHODIMP MapInvalidRect(UINT32 index, D2D1_RECT_L input, D2D1_RECT_L* output) const override {
        if (index >= 2 || !output) return E_INVALIDARG;
        const LONG pad = static_cast<LONG>(std::ceil(36.f * std::max(1.f, params_.scale)));
        output->left = input.left - pad;
        output->top = input.top - pad;
        output->right = input.right + pad;
        output->bottom = input.bottom + pad;
        return S_OK;
    }
};

void createIslandLiquidGlass(ID2D1Factory1* factory, ID2D1DeviceContext* context, ID2D1Effect** effect) {
    const auto* xml = LR"(<?xml version='1.0'?>
    <Effect>
      <Property name='DisplayName' type='string' value='DotIsle Island Liquid Glass'/>
      <Property name='Author' type='string' value='DotIsle'/>
      <Property name='Category' type='string' value='Material'/>
      <Property name='Description' type='string' value='Physical refractive liquid glass for island shell'/>
      <Inputs>
        <Input name='BackdropClear'/>
        <Input name='BackdropBlurred'/>
      </Inputs>
      <Property name='Frame' type='blob'><Property name='DisplayName' type='string' value='Frame'/></Property>
    </Effect>)";
    const D2D1_PROPERTY_BINDING binding{L"Frame", IslandLiquidGlassEffect::setParams, IslandLiquidGlassEffect::getParams};
    check(factory->RegisterEffectFromString(kLiquidGlassEffectId, xml, &binding, 1, IslandLiquidGlassEffect::create));
    check(context->CreateEffect(kLiquidGlassEffectId, effect));
}

} // namespace island
