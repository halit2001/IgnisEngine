#pragma once

#include <cstddef>
#include <cstdint>

using std::size_t;
using std::uint8_t;
using std::uint32_t;
using std::uintptr_t;

class TlsfAllocator
{
public:
    static constexpr int    ALIGN_SIZE_LOG2 = 4;                      
    static constexpr size_t ALIGN_SIZE = size_t(1) << ALIGN_SIZE_LOG2;
    static constexpr int    SL_INDEX_COUNT_LOG2 = 5;                      
    static constexpr int    SL_INDEX_COUNT = 1 << SL_INDEX_COUNT_LOG2;
    static constexpr int    FL_INDEX_MAX = 32;                      
    static constexpr int    FL_INDEX_SHIFT = SL_INDEX_COUNT_LOG2 + ALIGN_SIZE_LOG2;
    static constexpr int    FL_INDEX_COUNT = FL_INDEX_MAX - FL_INDEX_SHIFT + 1;
    static constexpr size_t SMALL_BLOCK_SIZE = size_t(1) << FL_INDEX_SHIFT;   

    static constexpr size_t BLOCK_FREE_BIT = 1 << 0;  
    static constexpr size_t BLOCK_PREV_FREE_BIT = 1 << 1;   

    struct BlockHeader
    {
        BlockHeader* prevPhysical;
        size_t       sizeAndFlags;
        BlockHeader* nextFree;
        BlockHeader* prevFree;
    };

    struct MappingIndex
    {
        int fl = 0;
        int sl = 0;
    };

    static constexpr size_t BLOCK_HEADER_OVERHEAD = sizeof(size_t);                     
    static constexpr size_t BLOCK_START_OFFSET = offsetof(BlockHeader, sizeAndFlags) + sizeof(size_t);

    static constexpr size_t BLOCK_SIZE_MIN = sizeof(BlockHeader) - sizeof(BlockHeader*);
    static_assert((BLOCK_SIZE_MIN + BLOCK_HEADER_OVERHEAD) % ALIGN_SIZE == 0, "Block size + overhead must be a multiple of ALIGN_SIZE");
    static constexpr size_t BLOCK_SIZE_MAX = size_t(1) << FL_INDEX_MAX;
    static constexpr size_t GAP_MINIMUM = sizeof(BlockHeader);

    explicit TlsfAllocator(size_t poolSize);
    ~TlsfAllocator();
    TlsfAllocator(const TlsfAllocator&) = delete;
    TlsfAllocator& operator=(const TlsfAllocator&) = delete;

    void* allocate(size_t size);
    void  deallocate(void* ptr);

    void* allocateAligned(size_t size, size_t alignment);
    void* reallocate(void* ptr, size_t newSize);
    void   reset();
    bool   owns(const void* ptr) const;
    size_t getAllocationSize(void* ptr);

    size_t getTotalSize() const;
    size_t getUsedMemory() const;
    size_t getFreeMemory() const;
    size_t getPeakUsedMemory() const;
    size_t getAllocationCount() const;
    size_t getLargestFreeBlock() const;
    float  getFragmentationRatio() const;

    bool validate() const;
    void debugPrint(const char* label) const;

    static int    ffs(uint32_t word);                               
    static int    fls(size_t word);                                 
    static size_t blockSize(const BlockHeader* block);
    static void   blockSetSize(BlockHeader* block, size_t size);
    static bool   blockIsLast(BlockHeader* block);            
    static bool   blockIsFree(const BlockHeader* block);
    static bool   blockIsPrevFree(const BlockHeader* block);
    static void   blockSetFree(BlockHeader* block);                 
    static void   blockSetUsed(BlockHeader* block);                 
    static void   blockSetPrevFree(BlockHeader* block);             
    static void   blockSetPrevUsed(BlockHeader* block);            

    static void* blockToPtr(BlockHeader* block);
    static BlockHeader* blockFromPtr(void* ptr);
    static BlockHeader* blockNext(BlockHeader* block);
    static BlockHeader* blockPrev(BlockHeader* block);
    static BlockHeader* blockLinkNext(BlockHeader* block);          
    static void         blockMarkAsFree(BlockHeader* block);
    static void         blockMarkAsUsed(BlockHeader* block);

    static size_t    alignUp(size_t value, size_t alignment);
    static size_t    alignDown(size_t value, size_t alignment);
    static uintptr_t alignUpPtr(uintptr_t addr, size_t alignment);
    static bool      isPowerOfTwo(size_t value);
    static size_t    adjustRequestSize(size_t size, size_t alignment);   

    static MappingIndex mappingInsert(size_t size);
    static MappingIndex mappingSearch(size_t size);

private:
    struct Control
    {
        BlockHeader nullBlock;                                    
        uint32_t    flBitmap;
        uint32_t    slBitmap[FL_INDEX_COUNT];
        BlockHeader* blocks[FL_INDEX_COUNT][SL_INDEX_COUNT];
    };

    struct SearchResult
    {
        BlockHeader* block = nullptr;
        MappingIndex index{};
    };

    SearchResult searchSuitableBlock(MappingIndex index) const;

    void         insertFreeBlock(BlockHeader* block, int fl, int sl);
    void         removeFreeBlock(BlockHeader* block, int fl, int sl);
    void         blockInsert(BlockHeader* block);                 
    void         blockRemove(BlockHeader* block);                   
    bool         blockCanSplit(const BlockHeader* block, size_t size) const;
    BlockHeader* blockSplit(BlockHeader* block, size_t size);     
    BlockHeader* blockMergePrev(BlockHeader* block);              
    BlockHeader* blockMergeNext(BlockHeader* block);
    BlockHeader* blockAbsorb(BlockHeader* prev, BlockHeader* block);

    void         createWithPool(void* mem, size_t bytes);       
    void         controlConstruct();                           
    BlockHeader* blockLocateFree(size_t size);                    
    void*        blockPrepareUsed(BlockHeader* block, size_t size); 
    void         blockTrimFree(BlockHeader* block, size_t size);
    void         blockTrimUsed(BlockHeader* block, size_t size);
    BlockHeader* blockTrimFreeLeading(BlockHeader* block, size_t gap);

    bool validateBitmaps(size_t* outListedCount) const;

    uint8_t* m_memory = nullptr; 
    size_t   m_poolSize = 0;
    Control* m_control = nullptr;   
    size_t   m_usedMemory = 0;
    size_t   m_peakUsed = 0;
    size_t   m_allocCount = 0;
};