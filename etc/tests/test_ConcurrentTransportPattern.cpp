// test_ConcurrentTransportPattern.cpp
//
// Best-effort concurrency stress test for the locking pattern used for
// controlTransport_/dataTransport_/liveDataTransport_ (see the locking-rule
// comment above those members in ADMBSAnalyser.h, and EpicsMutexGuard's definition there).
//
// This does NOT exercise the real ADMBSAnalyser class: that requires ADDriver/asyn, which is
// outside what the rest of etc/tests links against. Instead it reproduces the exact pattern --
// one thread repeatedly deletes and replaces a pointer under an epicsMutex (mirrors
// connect()/disconnect()/reconnect), another thread repeatedly checks the pointer for null and
// then uses it under the *same* mutex (mirrors asynDataWriteRead()/asynLiveDataRead()) -- using
// a real epicsMutexId so the actual EPICS primitive is exercised, not a stand-in.
//
// This is a stress/soak test, not a correctness proof: success means every iteration on both
// threads completed without a crash, use-after-free, or double-free. Build with
// `make SANITIZE=1` (see this directory's existing ASan/UBSan opt-in) for a much stronger
// guarantee than a plain build, since a plain build can pass by luck on a single run.

#include <cstdio>
#include <cstdlib>
#include <thread>
#include <atomic>
#include <epicsMutex.h>

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond) do { \
    if (!(cond)) { \
        std::fprintf(stderr, "FAIL  %s  (line %d): %s\n", testName, __LINE__, #cond); \
        ++g_fail; \
    } else { \
        ++g_pass; \
    } \
} while(0)

namespace {

// Stand-in for ITransport: "use()" touches heap-allocated state so a sanitizer or a crash
// would catch a reader seeing a deleted or half-constructed object.
struct ToyTransport {
    explicit ToyTransport(int tag) : tag_(tag), checksum_(tag * 31 + 7) {}
    ~ToyTransport() { tag_ = -1; checksum_ = -1; }  // poison on destruction
    bool isConsistent() const { return checksum_ == tag_ * 31 + 7; }
    int tag_;
    int checksum_;
};

}  // namespace

// Mirrors connect()/disconnect(): delete the old pointer and install a new one, entirely
// inside the guarded region, exactly like ADMBSConnectionManager.cpp's connect()/connectData().
static void writerThread(epicsMutexId mutex, std::atomic<ToyTransport*> &shared, int iterations)
{
    for (int i = 0; i < iterations; ++i) {
        ToyTransport *fresh = new ToyTransport(i);
        epicsMutexMustLock(mutex);
        ToyTransport *old = shared.load();
        delete old;
        shared.store(fresh);
        epicsMutexUnlock(mutex);
    }
    // Final state: delete whatever is left so the test doesn't leak (not itself part of the
    // thing under test).
    epicsMutexMustLock(mutex);
    delete shared.load();
    shared.store(nullptr);
    epicsMutexUnlock(mutex);
}

// Mirrors asynDataWriteRead()/asynLiveDataRead(): null-check and use must both happen inside
// the same guarded region as the writer's delete+replace, or a reader can observe a pointer
// the writer is mid-way through deleting.
static void readerThread(epicsMutexId mutex, std::atomic<ToyTransport*> &shared,
                          int iterations, std::atomic<int> &inconsistentCount)
{
    for (int i = 0; i < iterations; ++i) {
        epicsMutexMustLock(mutex);
        ToyTransport *p = shared.load();
        if (p != nullptr && !p->isConsistent()) {
            ++inconsistentCount;
        }
        epicsMutexUnlock(mutex);
    }
}

static void test_concurrent_delete_replace_and_read()
{
    const char *testName = __func__;
    const int iterations = 20000;

    epicsMutexId mutex = epicsMutexCreate();
    CHECK(mutex != nullptr);

    std::atomic<ToyTransport*> shared(nullptr);
    std::atomic<int> inconsistentCount(0);

    std::thread writer(writerThread, mutex, std::ref(shared), iterations);
    std::thread reader1(readerThread, mutex, std::ref(shared), iterations, std::ref(inconsistentCount));
    std::thread reader2(readerThread, mutex, std::ref(shared), iterations, std::ref(inconsistentCount));

    writer.join();
    reader1.join();
    reader2.join();

    // Reaching this line at all (no crash, no sanitizer abort) is most of what this test
    // checks; the counter catches a reader observing a half-destructed object even if that
    // somehow didn't crash outright.
    CHECK(inconsistentCount.load() == 0);
    CHECK(shared.load() == nullptr);  // writer cleaned up after its last iteration

    epicsMutexDestroy(mutex);
}

int main()
{
    test_concurrent_delete_replace_and_read();

    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
