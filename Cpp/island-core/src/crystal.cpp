#include "renderer.h"
#include "crystal.h"
#include <d2d1effectauthor.h>
#include <d2d1effecthelpers.h>
#include <wrl.h>
#include <cstring>
#include <crystal.h>

namespace island {
using namespace Microsoft::WRL;
constexpr GUID crystalId{0xa671b346, 0x61fb, 0x4f59, {0x91, 0x44, 0x92, 0x14, 0x8f, 0x82, 0x94, 0xbc}};
constexpr GUID shaderId{0x0ea8ac93, 0x30d4, 0x4313, {0x89, 0x14, 0x26, 0x67, 0x81, 0x91, 0x20, 0x54}};

class Crystal final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, ID2D1EffectImpl,
                                          ChainInterfaces<ID2D1DrawTransform, ID2D1Transform, ID2D1TransformNode>> {
    ComPtr<ID2D1DrawInfo> info;
    CrystalParams params{};

public:
    static HRESULT CALLBACK create(IUnknown** output) {
        auto instance = Make<Crystal>();
        if (!instance) return E_OUTOFMEMORY;
        *output = static_cast<ID2D1EffectImpl*>(instance.Detach());
        return S_OK;
    }
    static HRESULT CALLBACK setParams(IUnknown* effect, const BYTE* bytes, UINT32 size) {
        if (!bytes || size != sizeof(CrystalParams)) return E_INVALIDARG;
        auto self = static_cast<Crystal*>(static_cast<ID2D1EffectImpl*>(effect));
        std::memcpy(&self->params, bytes, size);
        return S_OK;
    }
    static HRESULT CALLBACK getParams(const IUnknown* effect, BYTE* bytes, UINT32 size, UINT32* actual) {
        if (actual) *actual = sizeof(CrystalParams);
        if (!bytes) return S_OK;
        if (size < sizeof(CrystalParams)) return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        auto self = static_cast<const Crystal*>(static_cast<const ID2D1EffectImpl*>(effect));
        std::memcpy(bytes, &self->params, sizeof(CrystalParams));
        return S_OK;
    }
    IFACEMETHODIMP Initialize(ID2D1EffectContext* context, ID2D1TransformGraph* graph) override {
        HRESULT result = context->LoadPixelShader(shaderId, crystalShader, sizeof(crystalShader));
        return FAILED(result) ? result : graph->SetSingleTransformNode(this);
    }
    IFACEMETHODIMP PrepareForRender(D2D1_CHANGE_TYPE) override {
        return info->SetPixelShaderConstantBuffer(reinterpret_cast<const BYTE*>(&params), sizeof(params));
    }
    IFACEMETHODIMP SetGraph(ID2D1TransformGraph*) override { return E_NOTIMPL; }
    IFACEMETHODIMP SetDrawInfo(ID2D1DrawInfo* drawInfo) override {
        info = drawInfo;
        return info->SetPixelShader(shaderId);
    }
    IFACEMETHODIMP_(UINT32) GetInputCount() const override { return 1; }
    IFACEMETHODIMP MapOutputRectToInputRects(const D2D1_RECT_L* output, D2D1_RECT_L* inputs,
                                             UINT32 count) const override {
        if (count != 1) return E_INVALIDARG;
        inputs[0] = *output;
        return S_OK;
    }
    IFACEMETHODIMP MapInputRectsToOutputRect(const D2D1_RECT_L* inputs, const D2D1_RECT_L*, UINT32 count,
                                             D2D1_RECT_L* output, D2D1_RECT_L* opaque) override {
        if (count != 1) return E_INVALIDARG;
        *output = inputs[0];
        *opaque = {};
        return S_OK;
    }
    IFACEMETHODIMP MapInvalidRect(UINT32 index, D2D1_RECT_L input, D2D1_RECT_L* output) const override {
        if (index != 0) return E_INVALIDARG;
        *output = input;
        return S_OK;
    }
};

void createCrystal(ID2D1Factory1* factory, ID2D1DeviceContext* context, ID2D1Effect** effect) {
    const auto xml = LR"(<?xml version='1.0'?>
    <Effect>
      <Property name='DisplayName' type='string' value='DotIsle Crystal'/>
      <Property name='Author' type='string' value='DotIsle'/>
      <Property name='Category' type='string' value='Material'/>
      <Property name='Description' type='string' value='Crystal and Energy'/>
      <Inputs><Input name='Cover'/></Inputs>
      <Property name='Frame' type='blob'><Property name='DisplayName' type='string' value='Frame'/></Property>
    </Effect>)";
    const D2D1_PROPERTY_BINDING binding{L"Frame", Crystal::setParams, Crystal::getParams};
    check(factory->RegisterEffectFromString(crystalId, xml, &binding, 1, Crystal::create));
    check(context->CreateEffect(crystalId, effect));
}
} // namespace island
