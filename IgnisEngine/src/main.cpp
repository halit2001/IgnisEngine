#include "FreeListAllocator.h"
#include "TlsfAllocator.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
/*
// ---------------------------------------------------------------------------
// Mini test altyapisi
// ---------------------------------------------------------------------------
static const char* g_test = "";
static uint32_t    g_seed = 0;
static long        g_iter = -1;   // sadece stres testinde >= 0

// assert yerine kendi makrom: -DNDEBUG ile de calisir
#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::printf("FAIL [%s] %s:%d  %s", g_test, __FILE__, __LINE__, #cond); \
            if (g_iter >= 0)                                                   \
                std::printf("  (seed=%u iter=%ld)", g_seed, g_iter);           \
            std::printf("\n");                                                 \
            std::exit(1);                                                      \
        }                                                                      \
    } while (0)

// Platformdan bagimsiz, deterministik RNG (splitmix64).
// std::uniform_int_distribution derleyiciler arasinda farkli dizi uretebilir,
// bu yuzden kendi uretecimi kullaniyorum.
struct Rng
{
    uint64_t state;
    explicit Rng(uint32_t seed) : state(seed) {}

    uint64_t next()
    {
        uint64_t z = (state += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }

    size_t range(size_t n) { return static_cast<size_t>(next() % n); }   // [0, n)
};

static void fillPattern(void* p, size_t n, uint8_t base)
{
    uint8_t* b = static_cast<uint8_t*>(p);
    for (size_t i = 0; i < n; ++i) b[i] = static_cast<uint8_t>(base + i);
}

static bool checkPattern(const void* p, size_t n, uint8_t base)
{
    const uint8_t* b = static_cast<const uint8_t*>(p);
    for (size_t i = 0; i < n; ++i)
        if (b[i] != static_cast<uint8_t>(base + i)) return false;
    return true;
}

static bool isAligned(const void* p, size_t a)
{
    return reinterpret_cast<uintptr_t>(p) % a == 0;
}

// Hepsi birlestiyse neredeyse butun buffer tek blok olarak alinabilmeli.
static void checkFullyCoalesced(FreeListAllocator& alloc)
{
    const size_t big = alloc.getTotalSize() - 64;
    void* p = alloc.allocate(big, 16);
    CHECK(p != nullptr);
    std::memset(p, 0xDD, big);   // tum alani yaz: tasma varsa ASan yakalar
    alloc.deallocate(p);
    CHECK(alloc.getUsedMemory() == 0);
}

// ---------------------------------------------------------------------------
// 1) Temel dongu
// ---------------------------------------------------------------------------
static void testBasicCycle()
{
    g_test = "basic";
    FreeListAllocator alloc(4096);

    CHECK(alloc.getUsedMemory() == 0);
    CHECK(alloc.getFreeMemory() == alloc.getTotalSize());

    void* p = alloc.allocate(64, 16);
    CHECK(p != nullptr);
    CHECK(alloc.getUsedMemory() >= 64);
    CHECK(alloc.getFreeMemory() == alloc.getTotalSize() - alloc.getUsedMemory());

    std::memset(p, 0x42, 64);
    alloc.deallocate(p);
    CHECK(alloc.getUsedMemory() == 0);

    checkFullyCoalesced(alloc);
}

// ---------------------------------------------------------------------------
// 2) Farkli hizalamalar
// ---------------------------------------------------------------------------
static void testAlignments()
{
    g_test = "alignments";
    FreeListAllocator alloc(1 << 16);

    const size_t aligns[] = { 1, 2, 4, 8, 16, 32, 64, 128, 256, 1024, 4096 };
    std::vector<void*> ptrs;

    for (size_t a : aligns)
    {
        void* p = alloc.allocate(10, a);
        CHECK(p != nullptr);
        CHECK(isAligned(p, a));
        std::memset(p, 0x11, 10);
        ptrs.push_back(p);
    }

    for (void* p : ptrs) alloc.deallocate(p);
    CHECK(alloc.getUsedMemory() == 0);
    checkFullyCoalesced(alloc);
}

// ---------------------------------------------------------------------------
// 3) Gecersiz girdiler
// ---------------------------------------------------------------------------
static void testInvalidInputs()
{
    g_test = "invalid-inputs";
    FreeListAllocator alloc(4096);

    CHECK(alloc.allocate(0, 16) == nullptr);    // size 0
    CHECK(alloc.allocate(16, 0) == nullptr);    // alignment 0
    CHECK(alloc.allocate(16, 3) == nullptr);    // 2'nin kuvveti degil
    CHECK(alloc.allocate(16, 24) == nullptr);

    alloc.deallocate(nullptr);                  // zararsiz olmali
    CHECK(alloc.getUsedMemory() == 0);
}

// ---------------------------------------------------------------------------
// 4) Bellek dolu
// ---------------------------------------------------------------------------
static void testOutOfMemory()
{
    g_test = "out-of-memory";
    FreeListAllocator alloc(1024);

    std::vector<void*> ptrs;
    void* p = nullptr;
    while (ptrs.size() < 1000 && (p = alloc.allocate(100, 16)) != nullptr)
        ptrs.push_back(p);

    CHECK(!ptrs.empty());
    CHECK(ptrs.size() < 1000);                  // sonunda nullptr donmus olmali
    CHECK(alloc.allocate(100, 16) == nullptr);

    // Bir blok birakinca yeniden allocate mumkun olmali
    alloc.deallocate(ptrs.back());
    ptrs.pop_back();
    void* again = alloc.allocate(100, 16);
    CHECK(again != nullptr);
    ptrs.push_back(again);

    for (void* q : ptrs) alloc.deallocate(q);
    CHECK(alloc.getUsedMemory() == 0);
    checkFullyCoalesced(alloc);
}

// ---------------------------------------------------------------------------
// 5) Split kenar durumu: artik FreeNode'dan kucuk kalirsa blok bolunmez.
//    Ic boyutlari bilmeden, buffer'a yakin boyutlari tarayarak her iki yolu
//    (bolunen / bolunmeyen) tetikliyoruz.
// ---------------------------------------------------------------------------
static void testSplitEdgeCase()
{
    g_test = "split-edge";
    FreeListAllocator alloc(256);
    const size_t total = alloc.getTotalSize();

    for (size_t n = total - 80; n <= total; ++n)
    {
        void* p = alloc.allocate(n, 16);
        if (p != nullptr)
        {
            CHECK(alloc.getUsedMemory() <= total);
            std::memset(p, 0xEE, n);
            alloc.deallocate(p);
        }
        CHECK(alloc.getUsedMemory() == 0);
        checkFullyCoalesced(alloc);   // blok kaybolmus olsaydi burada duserdi
    }
}

// ---------------------------------------------------------------------------
// 6) Serbest birakma siralari: 4 blogun tum 24 permutasyonu
//    (ileri / geri / iki yonlu birlesme hepsi tetiklenir)
// ---------------------------------------------------------------------------
static void testFreeOrders()
{
    g_test = "free-orders";
    FreeListAllocator alloc(4096);

    const size_t sizes[4] = { 50, 120, 33, 200 };
    int order[4] = { 0, 1, 2, 3 };

    do
    {
        void* p[4];
        bool freed[4] = { false, false, false, false };

        for (int i = 0; i < 4; ++i)
        {
            p[i] = alloc.allocate(sizes[i], 16);
            CHECK(p[i] != nullptr);
            fillPattern(p[i], sizes[i], static_cast<uint8_t>(0x10 + i));
        }

        for (int k = 0; k < 4; ++k)
        {
            // Hala yasayan komsularin verisi bozulmamis olmali
            for (int i = 0; i < 4; ++i)
                if (!freed[i]) CHECK(checkPattern(p[i], sizes[i], static_cast<uint8_t>(0x10 + i)));

            alloc.deallocate(p[order[k]]);
            freed[order[k]] = true;
        }

        CHECK(alloc.getUsedMemory() == 0);
        checkFullyCoalesced(alloc);

    } while (std::next_permutation(order, order + 4));
}

// ---------------------------------------------------------------------------
// 7) Asiri buyuk istekler (tasma kontrolleri)
// ---------------------------------------------------------------------------
static void testHugeRequests()
{
    g_test = "huge-requests";
    FreeListAllocator alloc(4096);

    CHECK(alloc.allocate(SIZE_MAX, 16) == nullptr);
    CHECK(alloc.allocate(SIZE_MAX - 1, 16) == nullptr);
    CHECK(alloc.allocate(SIZE_MAX - 15, 16) == nullptr);
    CHECK(alloc.allocate(SIZE_MAX / 2, 16) == nullptr);
    CHECK(alloc.allocate(alloc.getTotalSize() + 1, 16) == nullptr);

    const size_t hugeAlign = static_cast<size_t>(1) << (sizeof(size_t) * 8 - 1);
    CHECK(alloc.allocate(16, hugeAlign) == nullptr);
    CHECK(alloc.allocate(16, static_cast<size_t>(1) << 20) == nullptr);   // buffer'dan buyuk hizalama

    CHECK(alloc.getUsedMemory() == 0);
    checkFullyCoalesced(alloc);   // basarisiz istekler listeyi bozmamis olmali
}

// ---------------------------------------------------------------------------
// 8) reset()
// ---------------------------------------------------------------------------
static void testReset()
{
    g_test = "reset";
    FreeListAllocator alloc(4096);

    for (int i = 0; i < 10; ++i) CHECK(alloc.allocate(100, 16) != nullptr);
    CHECK(alloc.getUsedMemory() > 0);

    alloc.reset();
    CHECK(alloc.getUsedMemory() == 0);
    CHECK(alloc.getFreeMemory() == alloc.getTotalSize());
    checkFullyCoalesced(alloc);
}

// ---------------------------------------------------------------------------
// 9) Peak takibi
// ---------------------------------------------------------------------------
static void testPeak()
{
    g_test = "peak";
    FreeListAllocator alloc(4096);

    void* a = alloc.allocate(200, 16);
    void* b = alloc.allocate(300, 16);
    CHECK(a && b);

    const size_t peak = alloc.getPeakUsedMemory();
    CHECK(peak >= alloc.getUsedMemory());
    CHECK(peak >= 500);

    alloc.deallocate(a);
    alloc.deallocate(b);
    CHECK(alloc.getUsedMemory() == 0);
    CHECK(alloc.getPeakUsedMemory() == peak);   // free zirveyi dusurmemeli

    void* c = alloc.allocate(10, 16);           // daha kucuk istek zirveyi degistirmemeli
    CHECK(c != nullptr);
    CHECK(alloc.getPeakUsedMemory() == peak);
    alloc.deallocate(c);
}

// ---------------------------------------------------------------------------
// 10) Tohumlu rastgele stres testi
// ---------------------------------------------------------------------------
struct Live
{
    uint8_t* ptr;
    size_t   size;
    uint8_t  base;
};

static void testRandomStress(uint32_t seed)
{
    g_test = "random-stress";
    g_seed = seed;

    FreeListAllocator alloc(1 << 16);
    Rng rng(seed);

    std::vector<Live> live;
    size_t liveBytes = 0;
    const long iterations = 20000;

    for (long it = 0; it < iterations; ++it)
    {
        g_iter = it;

        const bool doAlloc = live.empty() || (live.size() < 200 && rng.range(100) < 55);

        if (doAlloc)
        {
            // Boyut: cogunlukla kucuk, ara sira orta, nadiren buyuk
            const size_t r = rng.range(100);
            size_t size;
            if (r < 90)      size = 1 + rng.range(128);
            else if (r < 99) size = 1 + rng.range(1024);
            else             size = 1 + rng.range(8192);

            const size_t align = static_cast<size_t>(1) << rng.range(8);   // 1..128

            uint8_t* p = static_cast<uint8_t*>(alloc.allocate(size, align));
            if (p != nullptr)
            {
                CHECK(isAligned(p, align));

                // Yasayan hicbir allocation ile cakismamali
                for (const Live& l : live)
                    CHECK(p + size <= l.ptr || l.ptr + l.size <= p);

                const uint8_t base = static_cast<uint8_t>(1 + rng.range(255));
                fillPattern(p, size, base);
                live.push_back({ p, size, base });
                liveBytes += size;
            }
            // nullptr donmesi (parcalanma / dolu) mesru, hata degil
        }
        else
        {
            const size_t idx = rng.range(live.size());
            const Live l = live[idx];

            // Birakmadan once veri bozulmamis olmali
            CHECK(checkPattern(l.ptr, l.size, l.base));

            alloc.deallocate(l.ptr);
            liveBytes -= l.size;
            live[idx] = live.back();
            live.pop_back();
        }

        CHECK(alloc.getUsedMemory() >= liveBytes);
        CHECK(alloc.getPeakUsedMemory() >= alloc.getUsedMemory());
        CHECK(alloc.getUsedMemory() <= alloc.getTotalSize());
    }

    // Kalanlari rastgele sirada birak
    while (!live.empty())
    {
        const size_t idx = rng.range(live.size());
        const Live l = live[idx];
        CHECK(checkPattern(l.ptr, l.size, l.base));
        alloc.deallocate(l.ptr);
        live[idx] = live.back();
        live.pop_back();
    }

    g_iter = -1;
    CHECK(alloc.getUsedMemory() == 0);
    checkFullyCoalesced(alloc);
}*/

// ---------------------------------------------------------------------------
using Block = TlsfAllocator::BlockHeader;

static int g_fail = 0;

static void checkEq(const char* name, long long expected, long long actual)
{
    const bool ok = (expected == actual);
    if (!ok) ++g_fail;
    std::printf("[%s] %-34s beklenen: %lld, gercek: %lld\n",
        ok ? "OK  " : "HATA", name, expected, actual);
}
/*
static void testDay1()
{
    std::printf("\n=== 1. GUN ===\n");

    checkEq("fls(1)", 0, TlsfAllocator::fls(1));
    checkEq("fls(256)", 8, TlsfAllocator::fls(256));
    checkEq("fls(1000)", 9, TlsfAllocator::fls(1000));
    checkEq("fls(0)", -1, TlsfAllocator::fls(0));

    checkEq("ffs(1)", 0, TlsfAllocator::ffs(1));
    checkEq("ffs(8)", 3, TlsfAllocator::ffs(8));
    checkEq("ffs(0x50)", 4, TlsfAllocator::ffs(0x50));
    checkEq("ffs(0)", -1, TlsfAllocator::ffs(0));

    Block h;
    std::memset(&h, 0, sizeof(h));

    TlsfAllocator::blockSetSize(&h, 32);
    checkEq("sizeAndFlags (32)", 32, (long long)h.sizeAndFlags);

    TlsfAllocator::blockSetFree(&h);
    checkEq("sizeAndFlags (32 + free)", 33, (long long)h.sizeAndFlags);
    checkEq("blockSize", 32, (long long)TlsfAllocator::blockSize(&h));
    checkEq("blockIsFree", 1, TlsfAllocator::blockIsFree(&h));
    checkEq("blockIsPrevFree", 0, TlsfAllocator::blockIsPrevFree(&h));

    TlsfAllocator::blockSetPrevFree(&h);
    checkEq("sizeAndFlags (+ prevFree)", 35, (long long)h.sizeAndFlags);

    // boyutu degistirince bayraklar korunmali
    TlsfAllocator::blockSetSize(&h, 64);
    checkEq("sizeAndFlags (64 + 2 bayrak)", 67, (long long)h.sizeAndFlags);
    checkEq("blockIsFree (bayrak korundu)", 1, TlsfAllocator::blockIsFree(&h));

    TlsfAllocator::blockSetUsed(&h);
    TlsfAllocator::blockSetPrevUsed(&h);
    checkEq("sizeAndFlags (bayraklar kapali)", 64, (long long)h.sizeAndFlags);
}

static void testDay2()
{
    std::printf("\n=== 2. GUN ===\n");

    // Yerlesim: a (boyut 32) -> b (boyut 32) -> sentinel (boyut 0)
    // blockNext = blok + 16 + boyut - 8  => blok basindan boyut + 8 ileri
    //   a = buffer + 0, b = buffer + 40, sentinel = buffer + 80
    alignas(16) uint8_t buffer[128];
    std::memset(buffer, 0, sizeof(buffer));

    Block* a = reinterpret_cast<Block*>(buffer + 0);
    Block* b = reinterpret_cast<Block*>(buffer + 40);
    Block* sentinel = reinterpret_cast<Block*>(buffer + 80);

    TlsfAllocator::blockSetSize(a, 32);
    TlsfAllocator::blockSetSize(b, 32);
    TlsfAllocator::blockSetSize(sentinel, 0);

    // blockToPtr / blockFromPtr
    void* userA = TlsfAllocator::blockToPtr(a);
    checkEq("blockToPtr(a) - a (byte)", 16,
        (long long)((uint8_t*)userA - (uint8_t*)a));
    checkEq("blockFromPtr(blockToPtr(a)) == a", 1,
        TlsfAllocator::blockFromPtr(userA) == a);

    // ileri gezinme
    checkEq("blockNext(a) == b", 1, TlsfAllocator::blockNext(a) == b);
    checkEq("blockNext(b) == sentinel", 1, TlsfAllocator::blockNext(b) == sentinel);

    // sentinel kontrolu
    checkEq("blockIsLast(a)", 0, TlsfAllocator::blockIsLast(a));
    checkEq("blockIsLast(sentinel)", 1, TlsfAllocator::blockIsLast(sentinel));

    // a bosalir: b'nin bayragi ve geri pointer'i guncellenmeli
    TlsfAllocator::blockMarkAsFree(a);j
    checkEq("a bos mu", 1, TlsfAllocator::blockIsFree(a));
    checkEq("b prevFree", 1, TlsfAllocator::blockIsPrevFree(b));
    checkEq("blockPrev(b) == a", 1, TlsfAllocator::blockPrev(b) == a);

    // a tekrar dolar
    TlsfAllocator::blockMarkAsUsed(a);
    checkEq("a bos mu (tekrar dolu)", 0, TlsfAllocator::blockIsFree(a));
    checkEq("b prevFree (kapandi)", 0, TlsfAllocator::blockIsPrevFree(b));

    // b bosalir: sentinel etkilenmeli
    TlsfAllocator::blockMarkAsFree(b);
    checkEq("sentinel prevFree", 1, TlsfAllocator::blockIsPrevFree(sentinel));
    checkEq("blockPrev(sentinel) == b", 1, TlsfAllocator::blockPrev(sentinel) == b);
}*/
/*
static void testDay3()
{
    std::printf("\n=== 3. GUN: mappingInsert ===\n");
    struct Case { size_t size; int fl; int sl; };
    const Case cases[] = {
        { 32, 0,  2 },
        { 112, 0,  7 },
        { 512, 1,  0 },
        { 1000, 1, 30 },
        { 5000, 4,  7 },
    };
    for (const Case& c : cases)
    {
        int fl = -1, sl = -1;
        TlsfAllocator::mappingInsert(c.size, &fl, &sl);
        std::printf("size %5zu -> (%d, %d)  beklenen (%d, %d)  %s\n",
            c.size, fl, sl, c.fl, c.sl,
            (fl == c.fl && sl == c.sl) ? "OK" : "HATA");
    }
}*/

static void testAdjustRequestSize()
{
    std::printf("\n=== 5. GUN: adjustRequestSize ===\n");

    const size_t A = TlsfAllocator::ALIGN_SIZE;

    checkEq("adjust(0)", 0, (long long)TlsfAllocator::adjustRequestSize(0, A));
    checkEq("adjust(1)", 24, (long long)TlsfAllocator::adjustRequestSize(1, A));
    checkEq("adjust(20)", 24, (long long)TlsfAllocator::adjustRequestSize(20, A));
    checkEq("adjust(24)", 24, (long long)TlsfAllocator::adjustRequestSize(24, A));
    checkEq("adjust(25)", 40, (long long)TlsfAllocator::adjustRequestSize(25, A));
    checkEq("adjust(40)", 40, (long long)TlsfAllocator::adjustRequestSize(40, A));
    checkEq("adjust(100)", 104, (long long)TlsfAllocator::adjustRequestSize(100, A));
    checkEq("adjust(SIZE_MAX)", 0, (long long)TlsfAllocator::adjustRequestSize(SIZE_MAX, A));
    checkEq("adjust(BLOCK_SIZE_MAX)", 0,
        (long long)TlsfAllocator::adjustRequestSize(TlsfAllocator::BLOCK_SIZE_MAX, A));
}

int main(int argc, char** argv)
{
    /*testDay1();
    testDay2();
    const uint32_t seed = argc > 1 ? static_cast<uint32_t>(std::strtoul(argv[1], nullptr, 10)) : 12345u;

    testBasicCycle();     std::printf("ok  basic\n");
    testAlignments();     std::printf("ok  alignments\n");
    testInvalidInputs();  std::printf("ok  invalid-inputs\n");
    testOutOfMemory();    std::printf("ok  out-of-memory\n");
    testSplitEdgeCase();  std::printf("ok  split-edge\n");
    testFreeOrders();     std::printf("ok  free-orders\n");
    testHugeRequests();   std::printf("ok  huge-requests\n");
    testReset();          std::printf("ok  reset\n");
    testPeak();           std::printf("ok  peak\n");
    for (uint32_t s = 1; s <= 200; ++s) testRandomStress(s); std::printf("ok  random-stress (200 seeds)\n");

    std::printf("ALL PASS\n");*/
    testAdjustRequestSize();
    std::printf("\n%s (hata sayisi: %d)\n",
        g_fail == 0 ? "TUM TESTLER GECTI" : "BAZI TESTLER BASARISIZ", g_fail);
    return g_fail;
}