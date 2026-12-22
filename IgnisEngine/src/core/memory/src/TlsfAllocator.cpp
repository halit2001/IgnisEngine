#include "TlsfAllocator.h"
#include <bit>
#include <cassert>
#include <algorithm>

TlsfAllocator::TlsfAllocator(size_t poolSize)
{
}

TlsfAllocator::~TlsfAllocator()
{
}

void* TlsfAllocator::allocate(size_t size)
{
    return nullptr;
}

void TlsfAllocator::deallocate(void* ptr)
{
}

void* TlsfAllocator::allocateAligned(size_t size, size_t alignment)
{
    return nullptr;
}

void* TlsfAllocator::reallocate(void* ptr, size_t newSize)
{
    return nullptr;
}

void TlsfAllocator::reset()
{
}

bool TlsfAllocator::owns(const void* ptr) const
{
    return false;
}

size_t TlsfAllocator::getAllocationSize(const void* ptr) const
{
    return 0;
}

bool TlsfAllocator::validate() const
{
    return false;
}

void TlsfAllocator::debugPrint(const char* label) const
{
}

int TlsfAllocator::ffs(uint32_t word)
{
    if (word == 0) return -1;
    return std::countr_zero(word);
}

int TlsfAllocator::fls(size_t word)
{
    if (word == 0) return -1;
    return std::bit_width(word) - 1;
}

size_t TlsfAllocator::blockSize(const BlockHeader* block)
{
    assert(block != nullptr);
    return block->sizeAndFlags & ~(BLOCK_FREE_BIT | BLOCK_PREV_FREE_BIT);
}

void TlsfAllocator::blockSetSize(BlockHeader* block, size_t size)
{
    assert(block != nullptr);
    assert((size & (BLOCK_FREE_BIT | BLOCK_PREV_FREE_BIT)) == 0);  
    assert(size == 0 || (size + BLOCK_HEADER_OVERHEAD) % ALIGN_SIZE == 0);  

    const size_t flags = block->sizeAndFlags & (BLOCK_FREE_BIT | BLOCK_PREV_FREE_BIT);
    block->sizeAndFlags = size | flags;
}

bool TlsfAllocator::blockIsLast(BlockHeader* block)
{
    assert(block != nullptr);
    return blockSize(block) == 0;
}

bool TlsfAllocator::blockIsFree(const BlockHeader* block)
{
    assert(block != nullptr);
    return (block->sizeAndFlags & BLOCK_FREE_BIT) != 0;
}

bool TlsfAllocator::blockIsPrevFree(const BlockHeader* block)
{
    assert(block != nullptr);
    return (block->sizeAndFlags & BLOCK_PREV_FREE_BIT) != 0;
}

void TlsfAllocator::blockSetFree(BlockHeader* block)
{
    assert(block != nullptr);
    block->sizeAndFlags |= BLOCK_FREE_BIT;
}

void TlsfAllocator::blockSetUsed(BlockHeader* block)
{
    assert(block != nullptr);
    block->sizeAndFlags &= ~BLOCK_FREE_BIT;
}

void TlsfAllocator::blockSetPrevFree(BlockHeader* block)
{
    assert(block != nullptr);
    block->sizeAndFlags |= BLOCK_PREV_FREE_BIT;
}

void TlsfAllocator::blockSetPrevUsed(BlockHeader* block)
{
    assert(block != nullptr);
    block->sizeAndFlags &= ~BLOCK_PREV_FREE_BIT;
}

void* TlsfAllocator::blockToPtr(BlockHeader* block)
{
    assert(block != nullptr);
    return static_cast<void*>(reinterpret_cast<uint8_t*>(block) + BLOCK_START_OFFSET);
}

TlsfAllocator::BlockHeader* TlsfAllocator::blockFromPtr(void* ptr)
{
    assert(ptr != nullptr);
    return reinterpret_cast<BlockHeader*>(reinterpret_cast<uint8_t*>(ptr) - BLOCK_START_OFFSET);
}

TlsfAllocator::BlockHeader* TlsfAllocator::blockNext(BlockHeader* block)
{
    assert(block != nullptr);
    assert(!blockIsLast(block));
    return reinterpret_cast<BlockHeader*>(reinterpret_cast<uint8_t*>(blockToPtr(block)) + blockSize(block) - BLOCK_HEADER_OVERHEAD);
}

TlsfAllocator::BlockHeader* TlsfAllocator::blockPrev(BlockHeader* block)
{
    assert(block != nullptr);
    assert(blockIsPrevFree(block));
    return block->prevPhysical;
}

TlsfAllocator::BlockHeader* TlsfAllocator::blockLinkNext(BlockHeader* block)
{
    assert(block != nullptr);

    BlockHeader* next = blockNext(block);
    assert(next != nullptr);

    next->prevPhysical = block;
    return next;
}

void TlsfAllocator::blockMarkAsFree(BlockHeader* block)
{
    assert(block != nullptr);
    BlockHeader* nextBlock = blockLinkNext(block);
    blockSetPrevFree(nextBlock);
    blockSetFree(block);
}

void TlsfAllocator::blockMarkAsUsed(BlockHeader* block)
{
    assert(block != nullptr);
    BlockHeader* nextBlock = blockNext(block);
    blockSetPrevUsed(nextBlock);
    blockSetUsed(block);
}

size_t TlsfAllocator::alignUp(size_t value, size_t alignment)
{
    return (value + alignment - 1) & ~(alignment - 1);
}

size_t TlsfAllocator::alignDown(size_t value, size_t alignment)
{
    return value & ~(alignment - 1);
}

uintptr_t TlsfAllocator::alignUpPtr(uintptr_t addr, size_t alignment)
{
    return (addr + alignment - 1) & ~(alignment - 1);
}

bool TlsfAllocator::isPowerOfTwo(size_t value)
{
    return value != 0 && (value & (value - 1)) == 0;
}

size_t TlsfAllocator::adjustRequestSize(size_t size, size_t alignment)
{
    assert(isPowerOfTwo(alignment));
    assert(alignment >= ALIGN_SIZE);

    if (size == 0 || size > BLOCK_SIZE_MAX) return 0;
    
    size_t adjusted = alignUp(size + BLOCK_HEADER_OVERHEAD, alignment) - BLOCK_HEADER_OVERHEAD;

    adjusted = std::max(adjusted, BLOCK_SIZE_MIN);

    if (adjusted > BLOCK_SIZE_MAX) return 0;

    assert((adjusted + BLOCK_HEADER_OVERHEAD) % ALIGN_SIZE == 0);

    return adjusted;
}

TlsfAllocator::MappingIndex TlsfAllocator::mappingInsert(size_t size)
{
    assert(size != 0);

    MappingIndex index{};

    if (size < SMALL_BLOCK_SIZE)
    {
        index.fl = 0;
        index.sl = static_cast<int>(size / (SMALL_BLOCK_SIZE / SL_INDEX_COUNT));
    }
    else
    {
        index.fl = fls(size);
        index.sl = static_cast<int>((size >> (index.fl - SL_INDEX_COUNT_LOG2)) ^ SL_INDEX_COUNT);
        index.fl -= FL_INDEX_SHIFT - 1;
    }

    assert(index.fl >= 0);
    assert(index.sl >= 0 && index.sl < SL_INDEX_COUNT);

    return index;
}

TlsfAllocator::MappingIndex TlsfAllocator::mappingSearch(size_t size)
{
    if (size >= SMALL_BLOCK_SIZE)
    {
        const size_t round = (size_t(1) << (fls(size) - SL_INDEX_COUNT_LOG2)) - 1;
        size += round;
    }
    return mappingInsert(size);
}

TlsfAllocator::SearchResult TlsfAllocator::searchSuitableBlock(MappingIndex index) const
{
    SearchResult result = {};

    int fl = index.fl;
    int sl = index.sl;

    uint32_t slMap = m_control->slBitmap[fl] & (~uint32_t(0) << sl);

    if (slMap == 0)
    {
        uint32_t flMap = m_control->flBitmap & (~uint32_t(0) << (fl + 1));

        if (flMap == 0) return result;

        fl = ffs(flMap);
        slMap = m_control->slBitmap[fl];
        assert(slMap != 0);
    }

    sl = ffs(slMap);

    BlockHeader* block = m_control->blocks[fl][sl];
    assert(block != nullptr);
    assert(block != &m_control->nullBlock);

    result.block = block;
    result.index.fl = fl;
    result.index.sl = sl;
    return result;
}

void TlsfAllocator::insertFreeBlock(BlockHeader* block, int fl, int sl)
{
    assert(block != nullptr);
    assert(fl >= 0 && fl < FL_INDEX_COUNT);
    assert(sl >= 0 && sl < SL_INDEX_COUNT);

    BlockHeader* current = m_control->blocks[fl][sl];

    assert(current && "Current block can not be null");
    assert((reinterpret_cast<uintptr_t>(blockToPtr(block)) & (ALIGN_SIZE - 1)) == 0);

    //  Insert the new block at the head of the list
    block->prevFree = &m_control->nullBlock;
    block->nextFree = current;
    current->prevFree = block;

    m_control->blocks[fl][sl] = block;
    m_control->flBitmap |= (1U << fl);
    m_control->slBitmap[fl] |= (1U << sl);
}

void TlsfAllocator::removeFreeBlock(BlockHeader* block, int fl, int sl)
{
    assert(block != nullptr && block != &m_control->nullBlock);
    assert(blockIsFree(block) && "Block is not in the free list (already allocated)");
    assert(fl >= 0 && fl < FL_INDEX_COUNT);
    assert(sl >= 0 && sl < SL_INDEX_COUNT);
    
    BlockHeader* prev = block->prevFree;
    BlockHeader* next = block->nextFree;

    assert(prev && "prev field can not be null");
    assert(next && "next field can not be null");

    next->prevFree = prev;
    prev->nextFree = next;
    block->prevFree = nullptr;
    block->nextFree = nullptr;

    if (m_control->blocks[fl][sl] == block)
    {
        assert(prev == &m_control->nullBlock);
        m_control->blocks[fl][sl] = next;

        if (next == &m_control->nullBlock)
        {
            m_control->slBitmap[fl] &= ~(1U << sl);

            if (m_control->slBitmap[fl] == 0)
            {
                m_control->flBitmap &= ~(1U << fl);
            }
        }
    }
}

void TlsfAllocator::blockInsert(BlockHeader* block)
{
    assert(block != nullptr && block != &m_control->nullBlock);
    assert(blockSize(block) >= BLOCK_SIZE_MIN);

    const MappingIndex index = mappingInsert(blockSize(block));
    insertFreeBlock(block, index.fl, index.sl);
}

void TlsfAllocator::blockRemove(BlockHeader* block)
{
    assert(block != nullptr && block != &m_control->nullBlock);
    assert(blockSize(block) >= BLOCK_SIZE_MIN);

    const MappingIndex index = mappingInsert(blockSize(block));
    removeFreeBlock(block, index.fl, index.sl);
}

bool TlsfAllocator::blockCanSplit(const BlockHeader* block, size_t size) const
{
    assert(block != nullptr);
    assert((size + BLOCK_HEADER_OVERHEAD) % ALIGN_SIZE == 0);

    return blockSize(block) >= size + BLOCK_HEADER_OVERHEAD + BLOCK_SIZE_MIN;
}

TlsfAllocator::BlockHeader* TlsfAllocator::blockSplit(BlockHeader* block, size_t size)
{
    assert(block != nullptr);
    assert(blockCanSplit(block, size));

    const size_t oldSize = blockSize(block);
    const size_t remainSize = oldSize - size - BLOCK_HEADER_OVERHEAD;

    BlockHeader* remaining = reinterpret_cast<BlockHeader*>(reinterpret_cast<uint8_t*>(blockToPtr(block)) + size - BLOCK_HEADER_OVERHEAD);

    assert((reinterpret_cast<uintptr_t>(blockToPtr(remaining)) & (ALIGN_SIZE - 1)) == 0);
    assert(remainSize >= BLOCK_SIZE_MIN);

    remaining->sizeAndFlags = 0;
    blockSetSize(remaining, remainSize);

    blockSetSize(block, size);
    assert(blockNext(block) == remaining);

    blockMarkAsFree(remaining);
    assert(blockSize(block) + blockSize(remaining) + BLOCK_HEADER_OVERHEAD == oldSize);
    (void)oldSize;

    return remaining;
}

TlsfAllocator::BlockHeader* TlsfAllocator::blockMergePrev(BlockHeader* block)
{
    assert(block && "Block to be merged can not be nullptr");

    if (blockIsPrevFree(block))
    {
        BlockHeader* prev = blockPrev(block);

        assert(prev && "Prev physical block can not be null to be merged");
        assert(blockIsFree(prev) && "Prev block is not free");

        blockRemove(prev);
        block = blockAbsorb(prev, block);
    }

    return block;
}

TlsfAllocator::BlockHeader* TlsfAllocator::blockMergeNext(BlockHeader* block)
{
    assert(block && "Block to be merged can not be nullptr");

    BlockHeader* next = blockNext(block);
    assert(next && "Next physical block can not be null to be merged");

    if (blockIsFree(next))
    {
        blockRemove(next);
        block = blockAbsorb(block, next);
    }

    return block;
}

TlsfAllocator::BlockHeader* TlsfAllocator::blockAbsorb(BlockHeader* prev, BlockHeader* block)
{
    assert(prev != nullptr && block != nullptr && "Cannot absorb blocks with null pointers.");
    assert(!blockIsLast(prev) && "Previous block is a sentinel block and cannot absorb another block.");
    assert(!blockIsLast(block) && "Target block to be absorbed is a sentinel block and cannot be merged.");
    assert(blockNext(prev) == block && "Blocks to be merged must be physically adjacent.");

    blockSetSize(prev, blockSize(prev) + BLOCK_HEADER_OVERHEAD + blockSize(block));
    blockLinkNext(prev);

    return prev;
}

void TlsfAllocator::createWithPool(void* mem, size_t bytes)
{
    assert(m_control != nullptr && "Control structure must be initialized first");
    assert(mem != nullptr && "Pool memory cannot be null");
    assert((reinterpret_cast<uintptr_t>(mem) & (ALIGN_SIZE - 1)) == 0 && "Pool memory must be 16-byte aligned");

    const size_t alignedBytes = alignDown(bytes, ALIGN_SIZE);
    constexpr size_t poolOverhead = 24;
    assert(alignedBytes >= poolOverhead + BLOCK_SIZE_MIN && "Pool size is too small");

    const size_t initialBlockSize = alignedBytes - poolOverhead;
    assert(initialBlockSize <= BLOCK_SIZE_MAX && "Pool size exceeds maximum block size");

    BlockHeader* block = reinterpret_cast<BlockHeader*>(mem);
    block->prevPhysical = nullptr;
    block->sizeAndFlags = 0;
    blockSetSize(block, initialBlockSize);

    BlockHeader* sentinel = blockNext(block);
    sentinel->prevPhysical = nullptr;
    sentinel->sizeAndFlags = 0;

    blockMarkAsFree(block);

    blockInsert(block);

    assert((reinterpret_cast<uintptr_t>(blockToPtr(block)) & (ALIGN_SIZE - 1)) == 0);
    assert(!blockIsPrevFree(block));
    assert(blockIsLast(sentinel));
    assert(reinterpret_cast<uint8_t*>(sentinel) + BLOCK_START_OFFSET == static_cast<uint8_t*>(mem) + alignedBytes);
}

void TlsfAllocator::controlConstruct()
{
    assert(m_control != nullptr);

    BlockHeader* nullBlock = &m_control->nullBlock;
    nullBlock->prevPhysical = nullptr;
    nullBlock->sizeAndFlags = 0;
    nullBlock->prevFree = nullBlock;
    nullBlock->nextFree = nullBlock;

    m_control->flBitmap = 0;

    for (int i = 0; i < FL_INDEX_COUNT; ++i)
    {
        m_control->slBitmap[i] = 0;
        for (int j = 0; j < SL_INDEX_COUNT; ++j)
        {
            m_control->blocks[i][j] = nullBlock;
        }
    }
}

TlsfAllocator::BlockHeader* TlsfAllocator::blockLocateFree(size_t size)
{
    BlockHeader* block = nullptr;
    SearchResult result{};

    if (size)
    {
        const MappingIndex index = mappingSearch(size);

        if (index.fl < FL_INDEX_COUNT)
        {
            result = searchSuitableBlock(index);
            block = result.block;
        }
    }

    if (block)
    {
        assert(blockSize(block) >= size);
        removeFreeBlock(block, result.index.fl, result.index.sl);
    }

    return block;
}

void* TlsfAllocator::blockPrepareUsed(BlockHeader* block, size_t size)
{
    void* ptr = nullptr;
    if (block != nullptr)
    {
        assert(size != 0 && "Allocation size must be non-zero");
        blockTrimFree(block, size);
        blockMarkAsUsed(block);
        ptr = blockToPtr(block);
    }
    return ptr;
}

void TlsfAllocator::blockTrimFree(BlockHeader* block, size_t size)
{
    assert(block != nullptr);
    assert(blockIsFree(block) && "Block must be free before trimming");

    if (blockCanSplit(block, size))
    {
        BlockHeader* remaining = blockSplit(block, size);
        blockLinkNext(block);
        blockSetPrevFree(remaining);
        blockInsert(remaining);

        assert(blockPrev(remaining) == block);
    }
}

void TlsfAllocator::blockTrimUsed(BlockHeader* block, size_t size)
{
    assert(block != nullptr);
    assert(!blockIsFree(block) && "Block must be used before trimming");

    if (blockCanSplit(block, size))
    {
        BlockHeader* remaining = blockSplit(block, size);
        blockSetPrevUsed(remaining);
        remaining = blockMergeNext(remaining);
        blockInsert(remaining);
    }
}

bool TlsfAllocator::validateBlock(const BlockHeader* block) const
{
    return false;
}

bool TlsfAllocator::validateBitmaps() const
{
    return false;
}

size_t TlsfAllocator::getTotalSize() const { return m_poolSize; }
size_t TlsfAllocator::getUsedMemory() const { return m_usedMemory; }
size_t TlsfAllocator::getFreeMemory() const { return m_poolSize - m_usedMemory; }
size_t TlsfAllocator::getPeakUsedMemory() const { return m_peakUsed; }

size_t TlsfAllocator::getAllocationCount() const { m_allocCount; }
size_t TlsfAllocator::getLargestFreeBlock() const
{
    if (!m_control || m_control->flBitmap == 0) return 0;

    const int fl = fls(m_control->flBitmap);
    assert(fl >= 0 && fl <= FL_INDEX_COUNT);

    const uint32_t slMap = m_control->slBitmap[fl];
    const int sl = fls(slMap);
    assert(sl >= 0 && sl <= SL_INDEX_COUNT);

    size_t maxSize = 0;
    for (const BlockHeader* current = m_control->blocks[fl][sl]; current != &m_control->nullBlock; current = current->nextFree)
    {
        maxSize = std::max(maxSize, blockSize(current));
    }

    return maxSize;
}

float TlsfAllocator::getFragmentationRatio() const
{
    return 0.0f;
}