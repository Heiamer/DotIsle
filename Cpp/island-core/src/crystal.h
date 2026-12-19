#pragma once
#include <d2d1_1.h>

namespace island {
struct CrystalParams {
    float width, height, radius, scale;
    float age, rippleAge, coverX, coverY;
    float alternate, coverRadius, padding[2];
};
void createCrystal(ID2D1Factory1* factory, ID2D1DeviceContext* context, ID2D1Effect** effect);
} // namespace island
