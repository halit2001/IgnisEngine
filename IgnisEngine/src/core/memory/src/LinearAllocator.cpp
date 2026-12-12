#include "LinearAllocator.h"
#include <cassert>
#include <cstdint> 

using std::uintptr_t;

LinearAllocator::LinearAllocator(size_t capacityBytes)
{
    m_capacity = capacityBytes;

    if (capacityBytes > 0) m_buffer = new uint8_t[capacityBytes];

    m_offset = 0;
    m_peakUsed = 0;
    m_allocationCount = 0;
}

LinearAllocator::~LinearAllocator()
{
    if (m_buffer != nullptr) 
    {
        delete[] m_buffer;
        m_buffer = nullptr;
    }
}

void* LinearAllocator::allocate(size_t size, size_t alignment)
{
    assert(alignment > 0 && (alignment & (alignment - 1)) == 0);

    if (size == 0 || m_buffer == nullptr) return nullptr;

    uintptr_t currentAddr = reinterpret_cast<uintptr_t>(m_buffer + m_offset);
    uintptr_t alignedAddr = (currentAddr + (alignment - 1)) & ~(alignment - 1);
    size_t padding = alignedAddr - currentAddr;

    if (padding > m_capacity - m_offset || size > m_capacity - m_offset - padding) return nullptr;

    m_offset += padding + size;
    ++m_allocationCount;

    if (m_offset > m_peakUsed) { m_peakUsed = m_offset; }

    return reinterpret_cast<void*>(alignedAddr);
}

void LinearAllocator::reset()
{
    m_offset = 0;
    m_allocationCount = 0;
}

size_t LinearAllocator::getMarker() const
{
    return m_offset;
}

void LinearAllocator::rewindTo(size_t marker)
{
    assert(marker <= m_offset);
    m_offset = marker;
}

size_t LinearAllocator::getCapacity() const
{
    return m_capacity;
}

size_t LinearAllocator::getUsed() const
{
    return m_offset;
}

size_t LinearAllocator::getPeakUsed() const
{
    return m_peakUsed;
}

size_t LinearAllocator::getAllocationCount() const
{
    return m_allocationCount;
}