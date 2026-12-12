#include "PoolAllocator.h"
#include <cstddef>
#include <cstdint>
#include <cassert>
#include <new>
#include <algorithm>
#include <cstring>
#include <utility>

PoolAllocator::PoolAllocator(size_t blockSize, size_t blockCount, size_t alignment)
{
    assert(blockSize > 0 && "Block size must be greater than 0");
    assert(blockCount > 0 && "Block count must be greater than 0");
    assert(alignment > 0 && (alignment & (alignment - 1)) == 0 && "Alignment must be a power of 2");

    m_blockCount = blockCount;
    m_alignment = alignment;

    size_t minSize = std::max(blockSize, sizeof(FreeNode));
    m_blockSize = alignUp(minSize, alignment);

    size_t totalSize = m_blockSize * m_blockCount;
    m_buffer = static_cast<uint8_t*>(::operator new(totalSize, std::align_val_t(m_alignment)));

    m_peakUsedBlockCount = 0;

    buildFreeList();
}

PoolAllocator::~PoolAllocator()
{
    if (m_buffer != nullptr)
    {
        ::operator delete(m_buffer, std::align_val_t(m_alignment));
        m_buffer = nullptr;
    }

    m_freeList = nullptr;
}

void* PoolAllocator::allocate()
{
    if (m_freeList == nullptr) return nullptr;

    FreeNode* node = m_freeList;
    m_freeList = node->next;

    --m_freeBlockCount;

    size_t usedBlocks = getUsedBlockCount();
    if (usedBlocks > m_peakUsedBlockCount) m_peakUsedBlockCount = usedBlocks;

#ifndef NDEBUG
    std::memset(node, 0xCD, m_blockSize);
#endif

    return static_cast<void*>(node);
}

void PoolAllocator::deallocate(void* ptr)
{
    if (!ptr) return;

    uint8_t* bytePtr = static_cast<uint8_t*>(ptr);
    uint8_t* endAddress = m_buffer + (m_blockSize * m_blockCount);
    assert(bytePtr >= m_buffer && bytePtr < endAddress && "Pointer out of pool bounds!");

    size_t offset = static_cast<size_t>(bytePtr - m_buffer);
    assert((offset % m_blockSize == 0) && "Pointer is not aligned to a block boundary!");

    FreeNode* node = reinterpret_cast<FreeNode*>(bytePtr);
#ifndef NDEBUG
    assert(!isInFreeList(node) && "Double free detected!");
    std::memset(bytePtr, 0xDD, m_blockSize);
#endif

    node->next = m_freeList;
    m_freeList = node;

    ++m_freeBlockCount;
}

void PoolAllocator::reset()
{
#ifndef NDEBUG
    std::memset(m_buffer, 0xDD, m_blockSize * m_blockCount);
#endif

    buildFreeList();
}

#ifndef NDEBUG
bool PoolAllocator::isInFreeList(const FreeNode* target) const
{
    const FreeNode* current = m_freeList;
    while (current != nullptr)
    {
        if (current == target) return true;
        current = current->next;
    }
    return false;
}
#endif

size_t PoolAllocator::alignUp(size_t size, size_t alignment) const
{
    assert(alignment > 0 && (alignment & (alignment - 1)) == 0);
    return (size + alignment - 1) & ~(alignment - 1);
}

void PoolAllocator::buildFreeList()
{
    if (m_buffer == nullptr || m_blockCount == 0)
    {
        m_freeList = nullptr;
        m_freeBlockCount = 0;
        return;
    }

    uint8_t* base = m_buffer;
    m_freeList = reinterpret_cast<FreeNode*>(base);
    FreeNode* current = m_freeList;

    for (size_t i = 1; i < m_blockCount ; ++i) 
    {
        FreeNode* nextNode = reinterpret_cast<FreeNode*>(base + (i * m_blockSize));
        current->next = nextNode;
        current = nextNode;
    }

    current -> next = nullptr;
    m_freeBlockCount = m_blockCount;
}

size_t PoolAllocator::getBlockSize() const { return m_blockSize; }

size_t PoolAllocator::getBlockCount() const { return m_blockCount; }

size_t PoolAllocator::getFreeBlockCount() const { return m_freeBlockCount; }

size_t PoolAllocator::getUsedBlockCount() const { return m_blockCount - m_freeBlockCount; }

size_t PoolAllocator::getPeakUsedBlockCount() const { return m_peakUsedBlockCount; }