#include "TlsfAllocator.h"
#include <iostream>
#include <vector>
#include <random>
#include <cstring>
#include <cstdint>
#include <cassert>

struct AllocationRecord {
    void* ptr = nullptr;
    size_t size = 0;
    size_t alignment = 0;
    uint8_t pattern = 0;
};

void RunTlsfStressTest() {
    std::cout << "=== TlsfAllocator Kapsamli Stres Testi Basliyor ===\n";

    const size_t POOL_SIZE = 64 * 1024 * 1024;
    TlsfAllocator tlsf(POOL_SIZE);

    assert(tlsf.validate() && "Baslangic validate() basarisiz!");

    const size_t MAX_ACTIVE_ALLOCS = 10000;
    const size_t TOTAL_ITERATIONS = 50000;

    std::vector<AllocationRecord> activeAllocs;
    activeAllocs.reserve(MAX_ACTIVE_ALLOCS);

    std::mt19937 rng(1337); 
    std::uniform_int_distribution<int> actionDist(0, 99);          
    std::uniform_int_distribution<size_t> sizeDist(16, 64 * 1024);  
    std::uniform_int_distribution<int> alignShiftDist(4, 8);        
    std::uniform_int_distribution<int> patternDist(1, 254);

    size_t allocCount = 0;
    size_t alignedAllocCount = 0;
    size_t reallocCount = 0;
    size_t freeCount = 0;

    for (size_t i = 0; i < TOTAL_ITERATIONS; ++i) {
        int action = actionDist(rng);

        if (activeAllocs.empty() || (activeAllocs.size() < MAX_ACTIVE_ALLOCS && action < 50)) {
            size_t reqSize = sizeDist(rng);
            size_t reqAlign = static_cast<size_t>(1) << alignShiftDist(rng);
            uint8_t fillPattern = static_cast<uint8_t>(patternDist(rng));

            void* ptr = nullptr;
            if (reqAlign <= 16) {
                ptr = tlsf.allocate(reqSize);
                allocCount++;
            }
            else {
                ptr = tlsf.allocateAligned(reqSize, reqAlign);
                alignedAllocCount++;
            }

            if (ptr != nullptr) {
                assert(tlsf.owns(ptr) && "HATA: owns(ptr) false dondu!");
                uintptr_t addr = reinterpret_cast<uintptr_t>(ptr);
                assert((addr % reqAlign == 0) && "HATA: Donen adres istenen hizalamaya uymuyor!");
                assert(tlsf.getAllocationSize(ptr) >= reqSize && "HATA: Ayrilan boyut istenenden kucuk!");

                std::memset(ptr, fillPattern, reqSize);

                activeAllocs.push_back({ ptr, reqSize, reqAlign, fillPattern });
            }
        }
        else if (action < 65 && !activeAllocs.empty()) {
            std::uniform_int_distribution<size_t> indexDist(0, activeAllocs.size() - 1);
            size_t idx = indexDist(rng);
            AllocationRecord& rec = activeAllocs[idx];

            if (rec.alignment <= 16) {
                uint8_t* bytePtr = static_cast<uint8_t*>(rec.ptr);
                for (size_t b = 0; b < rec.size; ++b) {
                    assert(bytePtr[b] == rec.pattern && "KRITIK HATA: Realloc oncesi veri bozulmus!");
                }

                size_t newSize = sizeDist(rng);
                void* newPtr = tlsf.reallocate(rec.ptr, newSize);

                if (newPtr != nullptr) {
                    size_t checkSize = std::min(rec.size, newSize);
                    uint8_t* newBytePtr = static_cast<uint8_t*>(newPtr);
                    for (size_t b = 0; b < checkSize; ++b) {
                        assert(newBytePtr[b] == rec.pattern && "KRITIK HATA: Reallocate eski veriyi korumamis!");
                    }

                    uint8_t newPattern = static_cast<uint8_t>(patternDist(rng));
                    std::memset(newPtr, newPattern, newSize);

                    rec.ptr = newPtr;
                    rec.size = newSize;
                    rec.pattern = newPattern;
                    reallocCount++;
                }
            }
        }
        else {
            std::uniform_int_distribution<size_t> indexDist(0, activeAllocs.size() - 1);
            size_t idx = indexDist(rng);
            AllocationRecord rec = activeAllocs[idx];

            uint8_t* bytePtr = static_cast<uint8_t*>(rec.ptr);
            for (size_t b = 0; b < rec.size; ++b) {
                if (bytePtr[b] != rec.pattern) {
                    std::cerr << "KRITIK HATA: Iterasyon " << i << " - Memory Corruption tespit edildi!\n";
                    std::abort();
                }
            }

            tlsf.deallocate(rec.ptr);

            activeAllocs[idx] = activeAllocs.back();
            activeAllocs.pop_back();
            freeCount++;
        }

        if (i % 2500 == 0) {
            if (!tlsf.validate()) {
                std::cerr << "KRITIK HATA: Iterasyon " << i << " sirasinda tlsf.validate() basarisiz oldu!\n";
                std::abort();
            }
        }
    }

    std::cout << "Dongu bitti -> Alloc: " << allocCount
        << " | AlignedAlloc: " << alignedAllocCount
        << " | Realloc: " << reallocCount
        << " | Free: " << freeCount << "\n";
    std::cout << "Pik Bellek Kullanimi: " << (tlsf.getPeakUsedMemory() / (1024 * 1024)) << " MB\n";
    std::cout << "Kalan " << activeAllocs.size() << " blok temizleniyor...\n";

    for (const auto& rec : activeAllocs) {
        uint8_t* bytePtr = static_cast<uint8_t*>(rec.ptr);
        for (size_t b = 0; b < rec.size; ++b) {
            assert(bytePtr[b] == rec.pattern && "KRITIK HATA: Final temizliginde veri bozulmasi!");
        }
        tlsf.deallocate(rec.ptr);
    }
    activeAllocs.clear();

    assert(tlsf.validate() && "Final validate() basarisiz!");
    assert(tlsf.getAllocationCount() == 0 && "HATA: Tum bloklar silinmesine ragmen allocation count 0 degil!");
    assert(tlsf.getUsedMemory() == 0 && "HATA: Bellek sizintisi (Memory Leak) var!");
    assert(tlsf.getFragmentationRatio() == 0.0f && "HATA: Bloklar tek parca halinde birlesmemis (Fragmentation > 0)!");

    std::cout << "=== MUKEMMEL! TlsfAllocator tum stres ve validate() testlerini %100 gecti! ===\n";
}
int main() {
    RunTlsfStressTest();
    return 0;
}