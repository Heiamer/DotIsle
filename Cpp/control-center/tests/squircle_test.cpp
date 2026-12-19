#include "squircle.h"

#include "test_check.h"
#include <cmath>
#include <iostream>

int main() {
    using namespace dotisle::geometry;

    // 1. Standard squircle path geometry invariants
    const auto p = buildSquirclePath(10.0f, 20.0f, 210.0f, 120.0f, 24.0f);
    CC_CHECK(std::abs(p.radius - 24.0f) < 1e-4f);
    CC_CHECK(std::abs(p.extX - 24.0f * kDefaultSquircleExtension) < 1e-3f);
    CC_CHECK(std::abs(p.extY - 24.0f * kDefaultSquircleExtension) < 1e-3f);
    // Closed loop: last corner end == start
    CC_CHECK(std::abs(p.corners[3].end.x - p.start.x) < 1e-4f);
    CC_CHECK(std::abs(p.corners[3].end.y - p.start.y) < 1e-4f);
    // All points stay strictly within bounding box
    auto checkInside = [&](SquirclePoint pt) {
        CC_CHECK(pt.x >= 10.0f - 1e-4f && pt.x <= 210.0f + 1e-4f);
        CC_CHECK(pt.y >= 20.0f - 1e-4f && pt.y <= 120.0f + 1e-4f);
    };
    checkInside(p.start);
    for (std::size_t i = 0; i < 4; ++i) {
        checkInside(p.lineEnds[i]);
        checkInside(p.corners[i].c1);
        checkInside(p.corners[i].c2);
        checkInside(p.corners[i].end);
    }

    // 2. Radius clamping for small boxes
    const auto small = buildSquirclePath(0.0f, 0.0f, 30.0f, 20.0f, 80.0f);
    CC_CHECK(std::abs(small.radius - 10.0f) < 1e-4f);
    CC_CHECK(small.extY <= 10.0f + 1e-4f);

    // 3. Concentric radii invariants: R_outer = R_inner + padding
    CC_CHECK(std::abs(concentricInnerRadius(24.0f, 8.0f) - 16.0f) < 1e-4f);
    CC_CHECK(std::abs(concentricInnerRadius(10.0f, 16.0f) - 0.0f) < 1e-4f);
    CC_CHECK(std::abs(concentricOuterRadius(16.0f, 8.0f) - 24.0f) < 1e-4f);

    std::cout << "squircle_test PASSED\n";
    return 0;
}
