#pragma once

#include <cstddef> // size_t ve max_align_t için
#include <cstdint> // uint8_t için
#include <new>     // placement new için
#include <utility> // std::forward için

using std::size_t;
using std::uint8_t;
using std::max_align_t;

class PoolAllocator
{
public:
    explicit PoolAllocator(size_t blockSize, size_t blockCount, size_t alignment = alignof(max_align_t));

    ~PoolAllocator();

    PoolAllocator(const PoolAllocator&) = delete;
    PoolAllocator& operator=(const PoolAllocator&) = delete;

    void* allocate();
    void deallocate(void* ptr);
    void reset();

    template <typename T, typename... Args>
    T* allocateNew(Args&&... args)
    {
        void* mem = allocate();
        if (mem == nullptr) return nullptr;
        return new (mem) T(std::forward<Args>(args)...);
    }

    template <typename T>
    void destroyAndDeallocate(T* obj)
    {
        if (obj == nullptr)
        {
            return;
        }

        obj->~T();
        deallocate(obj);
    }

    size_t getBlockSize() const;
    size_t getBlockCount() const;
    size_t getFreeBlockCount() const;
    size_t getUsedBlockCount() const;
    size_t getPeakUsedBlockCount() const;

private:
    struct FreeNode
    {
        FreeNode* next;
    };

private:
    size_t alignUp(size_t size, size_t alignment) const;
    void buildFreeList();

#ifndef NDEBUG
    bool isInFreeList(const FreeNode* target) const;
#endif

private:
    uint8_t* m_buffer = nullptr;        // Tüm blokların tutulduğu ham bellek başlangıcı
    FreeNode* m_freeList = nullptr;     // Sıradaki boş bloğun başlangıcı (boş blok yoksa nullptr)
    size_t m_blockSize = 0;             // Hizalama ve FreeNode sığacak şekilde ayarlanmış tek blok boyutu
    size_t m_blockCount = 0;            // Havuzdaki toplam blok sayısı
    size_t m_freeBlockCount = 0;        // Şu an boşta olan blok sayısı
    size_t m_peakUsedBlockCount = 0;    // Aynı anda kullanılan en yüksek blok sayısı
    size_t m_alignment = 0;
};