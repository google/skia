/*
 * Copyright 2021 Google LLC
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#include "tests/Test.h"

#include "include/core/SkM44.h"
#include "include/core/SkMatrix.h"
#include "include/core/SkScalar.h"
#include "src/gpu/graphite/geom/Transform.h"

#include <optional>

DEF_GRAPHITE_TEST(TransformTest, reporter, CtsEnforcement::kApiLevel_202604) {
    // TODO: Michael takes this over
    skgpu::graphite::Transform t{SkM44()};
    REPORTER_ASSERT(reporter, t.type() == skgpu::graphite::Transform::Type::kIdentity);
}

DEF_GRAPHITE_TEST(TransformInverseM33Test, reporter, CtsEnforcement::kNever) {
    auto check = [&](const SkM44& m) {
        skgpu::graphite::Transform t{m};
        std::optional<SkMatrix> expected = t.matrix().asM33().invert();
        REPORTER_ASSERT(reporter, t.valid() == expected.has_value());
        if (!t.valid() || !expected) {
            // inverseM33() can only be called on a valid Transform
            return;
        }
        SkMatrix actual = t.inverseM33();
        for (int i = 0; i < 9; ++i) {
            REPORTER_ASSERT(reporter, SkScalarNearlyEqual(actual.get(i), expected->get(i)));
        }
    };

    SkM44 perspZ;
    perspZ.setRC(3, 2, -1.f / 350.f);

    check(SkM44());                                                          // identity
    check(SkM44(SkMatrix::RotateDeg(37.f)));                                 // 2D (col 2 == 0)
    check(SkM44::Translate(4.f, -6.f, 15.f) * SkM44::Scale(2.f, 3.f, 5.f));  // 3D (col 2 == 0)
    check(perspZ);                                                           // Z-persp (row 2 == 0)
    check(perspZ * SkM44::Rotate({1.f, 0.f, 0.f}, SK_ScalarPI / 6.f));       // slow path
    check(SkM44(0.9f, -0.3f,  0.4f,  12.f,
                0.2f,  1.1f, -0.5f, -7.f,
                0.3f,  0.6f,  0.8f,  3.f,
                1e-3f, -2e-3f, 3e-3f, 1.f));                                 // slow path (general)


    // The remaining cases have no 3x3 inverse, so the Transform must be invalid. This is asserted
    // directly as well as via check().
    auto isInvalid = [](const SkM44& m) {
        return !skgpu::graphite::Transform{m}.valid();
    };

    SkM44 rotX90;
    rotX90.setRotateUnitSinCos({1.f, 0.f, 0.f}, 1.f, 0.f);
    check(rotX90);                                                           // i22 == 0
    REPORTER_ASSERT(reporter, isInvalid(rotX90));

    const SkM44 overflow(1e-15f, 1e15f,   0.f, 0.f,
                         0.f,    1e-15f, -1.f, 0.f,
                         0.f,    1.f,     0.f, 0.f,
                         0.f,    0.f,     0.f, 1.f);
    check(overflow);                                                         // overflow to inf
    REPORTER_ASSERT(reporter, isInvalid(overflow));
}

DEF_GRAPHITE_TEST(TransformInverseTest, reporter, CtsEnforcement::kNever) {
    // Valid 3x3 (identity), but its 4x4 inverse has a singular 3x3, so Inverse() is invalid.
    const SkM44 invM33Singular(1.f, 0.f, 0.f, 0.f,
                               0.f, 1.f, 1.f, 0.f,
                               0.f, 1.f, 0.f, 0.f,
                               0.f, 0.f, 0.f, 1.f);
    skgpu::graphite::Transform validT{invM33Singular};
    REPORTER_ASSERT(reporter, validT.valid());
    REPORTER_ASSERT(reporter, !skgpu::graphite::Transform::Inverse(validT).valid());
}
