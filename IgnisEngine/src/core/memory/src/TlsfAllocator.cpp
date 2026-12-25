#include "TlsfAllocator.h"
#include <bit>
#include <cassert>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <new>

TlsfAllocator::TlsfAllocator(size_t poolSize)
{
    const size_t controlSize = alignUp(sizeof(Control), ALIGN_SIZE);
    m_memory = static_cast<uint8_t*>(::operator new(controlSize + poolSize, std::align_val_t(ALIGN_SIZE)));
    m_poolSize = poolSize;
    m_control = new (m_memory) Control;
    controlConstruct();
    createWithPool(m_memory + controlSize, poolSize);
}

TlsfAllocator::~TlsfAllocator()
{
    ::operator delete(m_memory, std::align_val_t(ALIGN_SIZE));
    m_memory = nullptr;
    m_control = nullptr;
}

void* TlsfAllocator::allocate(size_t size)
{
    assert(m_control != nullptr);

    size_t adjusted = adjustRequestSize(size, ALIGN_SIZE);
    if (adjusted == 0) return nullptr;

    BlockHeader* block = blockLocateFree(adjusted);
    if (!block) return nullptr;

    void* ptr = blockPrepareUsed(block, adjusted);
    assert(ptr != nullptr && "ptr is nullptr");
    assert((reinterpret_cast<uintptr_t>(ptr) & (ALIGN_SIZE - 1)) == 0);

    m_usedMemory += blockSize(block);
    m_peakUsed = std::max(m_peakUsed, m_usedMemory);
    ++m_allocCount;

    return ptr;
}

void TlsfAllocator::deallocate(void* ptr)
{
    assert(m_control != nullptr);
    if (ptr == nullptr) return;

    assert(owns(ptr) && "ptr does not belong to this pool");

    BlockHeader* block = blockFromPtr(ptr);
    assert(!blockIsFree(block) && "Double free: block is already free");

    const size_t freedSize = blockSize(block);
    assert(freedSize >= BLOCK_SIZE_MIN);
    assert(m_usedMemory >= freedSize && m_allocCount > 0);

    blockMarkAsFree(block);
    block = blockMergePrev(block);
    block = blockMergeNext(block);
    blockInsert(block);

    m_usedMemory -= freedSize;
    --m_allocCount;
}

void* TlsfAllocator::allocateAligned(size_t size, size_t alignment)
{
    assert(m_control != nullptr);

    if (size == 0 || !isPowerOfTwo(alignment)) return nullptr;
    if (alignment <= ALIGN_SIZE) return allocate(size);

    const size_t adjusted = adjustRequestSize(size, ALIGN_SIZE);
    if (adjusted == 0) return nullptr;

    if (alignment > BLOCK_SIZE_MAX - GAP_MINIMUM || adjusted > BLOCK_SIZE_MAX - alignment - GAP_MINIMUM) return nullptr;

    const size_t sizeWithGap = adjustRequestSize(size + alignment + GAP_MINIMUM, ALIGN_SIZE);
    if (sizeWithGap == 0) return nullptr;

    BlockHeader* block = blockLocateFree(sizeWithGap);
    if (!block) return nullptr;

    const uintptr_t ptr = reinterpret_cast<uintptr_t>(blockToPtr(block));
    uintptr_t aligned = alignUp(ptr, alignment);
    size_t gap = aligned - ptr;

    if (gap != 0 && gap < GAP_MINIMUM)
    {
        aligned += alignment;
        gap = aligned - ptr;
    }

    if (gap != 0)  block = blockTrimFreeLeading(block, gap);

    void* resultPtr = blockPrepareUsed(block, adjusted);
    assert(resultPtr != nullptr);
    assert((reinterpret_cast<uintptr_t>(resultPtr) & (alignment - 1)) == 0);

    m_usedMemory += blockSize(block);
    m_peakUsed = std::max(m_peakUsed, m_usedMemory);
    ++m_allocCount;

    return resultPtr;
}

void* TlsfAllocator::reallocate(void* ptr, size_t newSize)
{
    assert(m_control != nullptr);

    if (ptr == nullptr) return allocate(newSize);

    if (newSize == 0)
    {
        deallocate(ptr);
        return nullptr;
    }

    assert(owns(ptr));
    BlockHeader* block = blockFromPtr(ptr);
    assert(!blockIsFree(block));

    const size_t adjusted = adjustRequestSize(newSize, ALIGN_SIZE);
    if (adjusted == 0) return nullptr;

    const size_t currentBlockSize = blockSize(block);
    BlockHeader* next = blockNext(block);
    const size_t combinedBlockSize = currentBlockSize + (blockIsFree(next) ? blockSize(next) + BLOCK_HEADER_OVERHEAD : 0);

    if (adjusted <= combinedBlockSize)
    {
        if (adjusted > currentBlockSize)
        {
            blockMergeNext(block);
            blockMarkAsUsed(block);
        }

        blockTrimUsed(block, adjusted);

        const size_t finalBlockSize = blockSize(block);
        m_usedMemory = m_usedMemory - currentBlockSize + finalBlockSize;
        m_peakUsed = std::max(m_peakUsed, m_usedMemory);

        return ptr;
    }

    void* newPtr = allocate(newSize);
    if (newPtr == nullptr) return nullptr;

    std::memcpy(newPtr, ptr, currentBlockSize);
    deallocate(ptr);

    return newPtr;
}

void TlsfAllocator::reset()
{
    assert(m_control != nullptr && m_memory != nullptr);
    const size_t controlSize = alignUp(sizeof(Control), ALIGN_SIZE);
    m_usedMemory = 0;
    m_peakUsed = 0;
    m_allocCount = 0;
    controlConstruct();
    createWithPool(m_memory + controlSize, m_poolSize);
}

bool TlsfAllocator::owns(const void* ptr) const
{
    if (!ptr || !m_memory) return false;
    const size_t controlSize = alignUp(sizeof(Control), ALIGN_SIZE);
    const uint8_t* poolBegin = m_memory + controlSize;
    const uint8_t* poolEnd = poolBegin + m_poolSize;
    const uint8_t* p = static_cast<const uint8_t*>(ptr);

    return p >= poolBegin && p < poolEnd;
}

size_t TlsfAllocator::getAllocationSize(void* ptr) 
{
    if (!ptr || !owns(ptr)) return 0;
    BlockHeader* block = blockFromPtr(ptr);
    return blockSize(block);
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
    constexpr size_t poolOverhead = BLOCK_START_OFFSET - BLOCK_HEADER_OVERHEAD + BLOCK_START_OFFSET;
    static_assert(poolOverhead == 24);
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

TlsfAllocator::BlockHeader* TlsfAllocator::blockTrimFreeLeading(BlockHeader* block, size_t gap)
{
    assert(block != nullptr);
    assert(blockIsFree(block));
    assert((gap & (ALIGN_SIZE - 1)) == 0);
    assert(gap >= GAP_MINIMUM);

    const size_t leadSize = gap - BLOCK_HEADER_OVERHEAD;
    assert(blockCanSplit(block, leadSize));

    BlockHeader* remaining = blockSplit(block, leadSize);
    blockSetPrevFree(remaining);
    blockLinkNext(block);

    blockInsert(block);

    return remaining;
}

size_t TlsfAllocator::getTotalSize() const { return m_poolSize; }
size_t TlsfAllocator::getUsedMemory() const { return m_usedMemory; }

size_t TlsfAllocator::getFreeMemory() const
{
    constexpr size_t poolOverhead = BLOCK_START_OFFSET - BLOCK_HEADER_OVERHEAD + BLOCK_START_OFFSET;
    const size_t usablePool = alignDown(m_poolSize, ALIGN_SIZE) - poolOverhead;
    return usablePool - m_usedMemory;
}

size_t TlsfAllocator::getPeakUsedMemory() const { return m_peakUsed; }
size_t TlsfAllocator::getAllocationCount() const { return m_allocCount; }

size_t TlsfAllocator::getLargestFreeBlock() const
{
    if (!m_control || m_control->flBitmap == 0) return 0;

    const int fl = fls(m_control->flBitmap);
    assert(fl >= 0 && fl < FL_INDEX_COUNT);

    const uint32_t slMap = m_control->slBitmap[fl];
    const int sl = fls(slMap);
    assert(sl >= 0 && sl < SL_INDEX_COUNT);

    size_t maxSize = 0;
    for (const BlockHeader* current = m_control->blocks[fl][sl]; current != &m_control->nullBlock; current = current->nextFree)
    {
        maxSize = std::max(maxSize, blockSize(current));
    }

    return maxSize;
}

float TlsfAllocator::getFragmentationRatio() const
{
    const size_t freeMem = getFreeMemory();
    if (freeMem == 0) return 0.0f;
    const size_t largest = getLargestFreeBlock();
    return 1.0f - (static_cast<float>(largest) / static_cast<float>(freeMem));
}

#define TLSF_VALIDATE(cond)                                                      \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::printf("TLSF validate HATA: %s  (satir %d)\n", #cond, __LINE__); \
            return false;                                                        \
        }                                                                        \
    } while (0)

bool TlsfAllocator::validateBitmaps(size_t* outListedCount) const
{
    size_t listed = 0;
    const size_t maxBlocks = m_poolSize / BLOCK_SIZE_MIN + 1; 

    for (int fl = 0; fl < FL_INDEX_COUNT; ++fl)
    {
        const bool flBit = (m_control->flBitmap & (1U << fl)) != 0;
        TLSF_VALIDATE(flBit == (m_control->slBitmap[fl] != 0));

        for (int sl = 0; sl < SL_INDEX_COUNT; ++sl)
        {
            const bool slBit = (m_control->slBitmap[fl] & (1U << sl)) != 0;
            BlockHeader* head = m_control->blocks[fl][sl];

            TLSF_VALIDATE(head != nullptr);
            TLSF_VALIDATE(slBit == (head != &m_control->nullBlock));

            BlockHeader* prev = &m_control->nullBlock;
            size_t count = 0;

            for (BlockHeader* cur = head; cur != &m_control->nullBlock; cur = cur->nextFree)
            {
                TLSF_VALIDATE(++count <= maxBlocks);           
                TLSF_VALIDATE(cur->prevFree == prev);            
                TLSF_VALIDATE(blockIsFree(cur));            
                TLSF_VALIDATE(!blockIsPrevFree(cur));            

                const size_t size = blockSize(cur);
                TLSF_VALIDATE(size >= BLOCK_SIZE_MIN && size <= BLOCK_SIZE_MAX);

                const MappingIndex idx = mappingInsert(size);
                TLSF_VALIDATE(idx.fl == fl && idx.sl == sl);      

                prev = cur;
            }
            listed += count;
        }
    }

    *outListedCount = listed;
    return true;
}

bool TlsfAllocator::validate() const
{
    TLSF_VALIDATE(m_control != nullptr && m_memory != nullptr);

    size_t listedCount = 0;
    if (!validateBitmaps(&listedCount)) return false;

    const size_t controlSize = alignUp(sizeof(Control), ALIGN_SIZE);
    uint8_t* poolBegin = m_memory + controlSize;
    const size_t alignedPool = alignDown(m_poolSize, ALIGN_SIZE);
    uint8_t* sentinelAddr = poolBegin + alignedPool - BLOCK_START_OFFSET;

    BlockHeader* block = reinterpret_cast<BlockHeader*>(poolBegin);
    BlockHeader* prev = nullptr;
    bool prevWasFree = false;         

    size_t freeCount = 0, usedCount = 0, usedBytes = 0;

    while (!blockIsLast(block))
    {
        const size_t size = blockSize(block);
        TLSF_VALIDATE(size >= BLOCK_SIZE_MIN);
        TLSF_VALIDATE((size + BLOCK_HEADER_OVERHEAD) % ALIGN_SIZE == 0);         
        TLSF_VALIDATE((reinterpret_cast<uintptr_t>(blockToPtr(block)) % ALIGN_SIZE) == 0);

        TLSF_VALIDATE(blockIsPrevFree(block) == prevWasFree);
        if (prevWasFree)
        {
            TLSF_VALIDATE(block->prevPhysical == prev);
        }

        const bool isFree = blockIsFree(block);
        TLSF_VALIDATE(!(prevWasFree && isFree));       

        if (isFree)
        {
            ++freeCount;

            const MappingIndex idx = mappingInsert(size);
            TLSF_VALIDATE(idx.fl < FL_INDEX_COUNT);
            bool found = false;
            for (BlockHeader* cur = m_control->blocks[idx.fl][idx.sl];
                 cur != &m_control->nullBlock; cur = cur->nextFree)
            {
                if (cur == block) { found = true; break; }
            }
            TLSF_VALIDATE(found);
        }
        else
        {
            ++usedCount;
            usedBytes += size;
        }

        BlockHeader* next = blockNext(block);
        TLSF_VALIDATE(reinterpret_cast<uint8_t*>(next) > reinterpret_cast<uint8_t*>(block));
        TLSF_VALIDATE(reinterpret_cast<uint8_t*>(next) <= sentinelAddr);

        prevWasFree = isFree;
        prev = block;
        block = next;
    }

    TLSF_VALIDATE(reinterpret_cast<uint8_t*>(block) == sentinelAddr);
    TLSF_VALIDATE(!blockIsFree(block));                       
    TLSF_VALIDATE(blockIsPrevFree(block) == prevWasFree);
    if (prevWasFree)
    {
        TLSF_VALIDATE(block->prevPhysical == prev);
    }

    TLSF_VALIDATE(listedCount == freeCount);

    TLSF_VALIDATE(usedBytes == m_usedMemory);
    TLSF_VALIDATE(usedCount == m_allocCount);

    return true;
}

#undef TLSF_VALIDATE