#include "FreeListAllocator.h"
#include <cstddef>
#include <cstdint>
#include <cassert>
#include <new>
#include <algorithm>

bool FreeListAllocator::isPowerOfTwo(size_t value) noexcept
{
    return value != 0 && (value & (value - 1)) == 0;
}

uintptr_t FreeListAllocator::alignUp(uintptr_t value, uintptr_t alignment) noexcept
{
    return (value + alignment - 1) & ~(alignment - 1);
}

FreeListAllocator::FreeListAllocator(size_t totalSize)
{
    init(totalSize);
}

FreeListAllocator::~FreeListAllocator()
{
    release();
}

void FreeListAllocator::release() noexcept
{
    if (m_buffer != nullptr)
    {
        ::operator delete(m_buffer, std::align_val_t(m_alignment));
        m_buffer = nullptr;
    }
    m_freeHead = nullptr;
    m_totalSize = 0;
    m_usedMemory = 0;
    m_peakUsedMemory = 0;
}

void FreeListAllocator::init(size_t totalSize)
{
    assert(isPowerOfTwo(m_alignment));

    release();

    totalSize = std::max(totalSize, sizeof(FreeNode));
    assert(totalSize <= SIZE_MAX - (alignof(FreeNode) - 1));
    totalSize = static_cast<size_t>(alignUp(totalSize, alignof(FreeNode)));

    m_buffer = static_cast<uint8_t*>(::operator new(totalSize, std::align_val_t(m_alignment)));
    m_totalSize = totalSize;

    reset();
}

void FreeListAllocator::reset()
{
    if (m_buffer == nullptr) return;
    m_usedMemory = 0;

    FreeNode* node = new (m_buffer) FreeNode;
    node->blockSize = m_totalSize;
    node->next = nullptr;
    node->prev = nullptr;
    m_freeHead = node;
}

void* FreeListAllocator::allocate(size_t size, size_t alignment)
{
    if (size == 0 || !isPowerOfTwo(alignment)) return nullptr;

    constexpr size_t headerSize = sizeof(AllocationHeader);

    alignment = std::max(alignment, alignof(AllocationHeader));

    if (alignment > SIZE_MAX - headerSize - alignof(FreeNode)) return nullptr;
    if (size > SIZE_MAX - headerSize - alignment - alignof(FreeNode)) return nullptr;

    size_t padding = 0;
    size_t requiredSize = 0;
    FreeNode* node = findFirst(size, alignment, padding, requiredSize);
    if (node == nullptr) return nullptr;

    FreeNode* prev = node->prev;
    size_t blockSize = node->blockSize;

    removeNode(node);

    if (blockSize - requiredSize >= sizeof(FreeNode))
    {
        splitBlock(prev, node, requiredSize);
        blockSize = requiredSize;
    }

    const uintptr_t headerAddress = reinterpret_cast<uintptr_t>(node) + padding;

    AllocationHeader* header = new (reinterpret_cast<void*>(headerAddress)) AllocationHeader;
    header->blockSize = blockSize;
    header->padding = padding;

    m_usedMemory += blockSize;
    m_peakUsedMemory = std::max(m_peakUsedMemory, m_usedMemory);

    return reinterpret_cast<void*>(headerAddress + headerSize);
}

void FreeListAllocator::deallocate(void* ptr)
{
    if (ptr == nullptr) return;

    constexpr size_t headerSize = sizeof(AllocationHeader);

    const uintptr_t bufferStart = reinterpret_cast<uintptr_t>(m_buffer);
    const uintptr_t bufferEnd = bufferStart + m_totalSize;
    const uintptr_t alignedAddr = reinterpret_cast<uintptr_t>(ptr);

    const bool owned = alignedAddr >= bufferStart + headerSize && alignedAddr < bufferEnd;
    assert(owned && "pointer was not allocated by this allocator");
    if (!owned) return;

    const uintptr_t headerAddr = alignedAddr - headerSize;
    const AllocationHeader* header = reinterpret_cast<const AllocationHeader*>(headerAddr);

    const size_t blockSize = header->blockSize;
    const size_t padding = header->padding;

    assert(padding <= headerAddr - bufferStart && "corrupted header: padding");
    const uintptr_t blockStart = headerAddr - padding;

    assert(blockStart >= bufferStart && "blockStart is before buffer start");
    assert(blockStart + blockSize <= bufferEnd && "block exceeds buffer end");
    assert((blockStart & (alignof(FreeNode) - 1)) == 0 && "blockStart is not aligned to FreeNode");
    assert(blockSize >= sizeof(FreeNode) && "blockSize is smaller than FreeNode");
    assert(m_usedMemory >= blockSize && "m_usedMemory underflow on deallocate");

    m_usedMemory -= blockSize;

    FreeNode* freeNode = new (reinterpret_cast<void*>(blockStart)) FreeNode;
    freeNode->blockSize = blockSize;
    freeNode->prev = nullptr;
    freeNode->next = nullptr;

    FreeNode* prevNode = findInsertPosition(freeNode);
    insertNode(prevNode, freeNode);
    coalesce(freeNode);
}

void FreeListAllocator::insertNode(FreeNode* previousNode, FreeNode* newNode)
{
    assert(newNode != nullptr);

    if (previousNode == nullptr)
    {
        newNode->prev = nullptr;
        newNode->next = m_freeHead;
        if (m_freeHead != nullptr) m_freeHead->prev = newNode;
        m_freeHead = newNode;
    }
    else
    {
        newNode->prev = previousNode;
        newNode->next = previousNode->next;
        if (previousNode->next != nullptr) previousNode->next->prev = newNode;
        previousNode->next = newNode;
    }
}

void FreeListAllocator::removeNode(FreeNode* deleteNode)
{
    assert(deleteNode != nullptr);

    if (deleteNode->prev == nullptr)
    {
        m_freeHead = deleteNode->next;
    }
    else
    {
        deleteNode->prev->next = deleteNode->next;
    }

    if (deleteNode->next != nullptr)
    {
        deleteNode->next->prev = deleteNode->prev;
    }

    deleteNode->prev = nullptr;
    deleteNode->next = nullptr;
}

FreeListAllocator::FreeNode* FreeListAllocator::findFirst(size_t size, size_t alignment, size_t& padding, size_t& requiredSize) const
{
    constexpr size_t headerSize = sizeof(AllocationHeader);

    for (FreeNode* current = m_freeHead; current != nullptr; current = current->next)
    {
        const uintptr_t rawAddress = reinterpret_cast<uintptr_t>(current) + headerSize;
        const uintptr_t alignedAddress = alignUp(rawAddress, alignment);
        const size_t pad = static_cast<size_t>(alignedAddress - rawAddress);

        size_t required = std::max(pad + headerSize + size, sizeof(FreeNode));
        required = static_cast<size_t>(alignUp(required, alignof(FreeNode)));

        if (required <= current->blockSize)
        {
            padding = pad;
            requiredSize = required;
            return current;
        }
    }

    padding = 0;
    requiredSize = 0;
    return nullptr;
}

FreeListAllocator::FreeNode* FreeListAllocator::findInsertPosition(FreeNode* newNode) const
{
    FreeNode* current = m_freeHead;
    FreeNode* prev = nullptr;

    while (current != nullptr && reinterpret_cast<uintptr_t>(current) < reinterpret_cast<uintptr_t>(newNode))
    {
        prev = current;
        current = current->next;
    }

    return prev;
}

void FreeListAllocator::splitBlock(FreeNode* prev, FreeNode* node, size_t requiredTotalSize)
{
    const uintptr_t startAddress = reinterpret_cast<uintptr_t>(node) + requiredTotalSize;
    assert((startAddress & (alignof(FreeNode) - 1)) == 0);

    FreeNode* newNode = new (reinterpret_cast<void*>(startAddress)) FreeNode;
    newNode->blockSize = node->blockSize - requiredTotalSize;
    newNode->prev = nullptr;
    newNode->next = nullptr;

    insertNode(prev, newNode);
}

void FreeListAllocator::coalesce(FreeNode* node)
{
    assert(node != nullptr);

    if (FreeNode* nextNode = node->next)
    {
        if (reinterpret_cast<uintptr_t>(node) + node->blockSize == reinterpret_cast<uintptr_t>(nextNode))
        {
            node->blockSize += nextNode->blockSize;
            removeNode(nextNode);
        }
    }

    if (FreeNode* prevNode = node->prev)
    {
        if (reinterpret_cast<uintptr_t>(prevNode) + prevNode->blockSize == reinterpret_cast<uintptr_t>(node))
        {
            prevNode->blockSize += node->blockSize;
            removeNode(node);
        }
    }
}

size_t FreeListAllocator::getTotalSize() const { return m_totalSize; }
size_t FreeListAllocator::getUsedMemory() const { return m_usedMemory; }
size_t FreeListAllocator::getFreeMemory() const { return m_totalSize - m_usedMemory; }
size_t FreeListAllocator::getPeakUsedMemory() const { return m_peakUsedMemory; }