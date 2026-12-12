#pragma once

#include <cstddef> 
#include <cstdint> 
#include <new>   
#include <utility> 

using std::size_t;
using std::uint8_t;
using std::max_align_t;

class LinearAllocator
{
public:

    explicit LinearAllocator(size_t capacityBytes);

    ~LinearAllocator();

    LinearAllocator(const LinearAllocator&) = delete;
    LinearAllocator& operator=(const LinearAllocator&) = delete;

    void* allocate(size_t size, size_t alignment = alignof(max_align_t));
    void reset();

    template <typename T, typename... Args>
    T* allocateNew(Args&&... args)
    {
        void* rawMemory = allocate(sizeof(T), alignof(T));
        if (rawMemory == nullptr) return nullptr;
        return new (rawMemory) T(std::forward<Args>(args)...);
    }

    size_t getMarker() const;
    void rewindTo(size_t marker);
    size_t getCapacity() const;
    size_t getUsed() const;
    size_t getPeakUsed() const;
    size_t getAllocationCount() const;

private:
    uint8_t* m_buffer = nullptr;
    size_t m_capacity = 0;
    size_t m_offset = 0;
    size_t m_peakUsed = 0;
    size_t m_allocationCount = 0;
};
