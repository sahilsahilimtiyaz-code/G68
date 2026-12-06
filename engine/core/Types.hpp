#pragma once

#include <cstdint>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace g68 {

using u8  = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using i32 = std::int32_t;
using i64 = std::int64_t;
using f32 = float;
using f64 = double;

struct Extent2D {
    u32 width = 0;
    u32 height = 0;
};

struct AABB {
    f32 min[3]{0.0f, 0.0f, 0.0f};
    f32 max[3]{0.0f, 0.0f, 0.0f};
};

} // namespace g68
