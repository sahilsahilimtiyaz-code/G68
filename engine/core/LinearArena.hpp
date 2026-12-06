#pragma once

#include "engine/core/Types.hpp"
#include <cassert>
#include <cstring>
#include <vector>

namespace g68 {

// Fixed-capacity typed pool / scratch array: zero heap allocations during hot render/update loop.
template <typename T>
class FixedFrameBuffer {
public:
    FixedFrameBuffer() = default;

    void init(size_t maxCapacity) {
        m_storage.resize(maxCapacity);
        m_count = 0;
    }

    void clear() noexcept { m_count = 0; }
    void truncate(size_t newCount) noexcept {
        if (newCount < m_count) {
            m_count = newCount;
        }
    }

    bool push_back(const T& item) noexcept {
        if (m_count >= m_storage.size()) {
            return false;
        }
        m_storage[m_count++] = item;
        return true;
    }

    T* allocate(size_t n = 1) noexcept {
        if (m_count + n > m_storage.size()) {
            return nullptr;
        }
        T* ptr = &m_storage[m_count];
        m_count += n;
        return ptr;
    }

    const T* data() const noexcept { return m_storage.data(); }
    T* data() noexcept { return m_storage.data(); }
    size_t size() const noexcept { return m_count; }
    size_t capacity() const noexcept { return m_storage.size(); }
    bool empty() const noexcept { return m_count == 0; }

    const T& operator[](size_t i) const noexcept { return m_storage[i]; }
    T& operator[](size_t i) noexcept { return m_storage[i]; }

private:
    std::vector<T> m_storage;
    size_t m_count = 0;
};

} // namespace g68
