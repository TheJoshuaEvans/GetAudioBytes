// Standalone correctness test for RingBuffer's peek/drain bookkeeping - no
// WASAPI/COM involved, so unlike console_test this doesn't need audio
// playing (or even a sound device) to run, and it's deterministic. Exercises
// the wraparound and overrun edge cases directly: those only show up after
// specific sequences of writes/reads, which is exactly what's easy to get
// subtly wrong (and hard to notice) when eyeballing modular-arithmetic code.

#include "ring_buffer.h"

#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace gab;

namespace {

// A hand-rolled check instead of <cassert>: assert() compiles to nothing
// when NDEBUG is defined, which MSVC's Release config (the one CI actually
// builds and runs) always does. An assert-based test suite would silently
// stop checking anything and still report success.
void Check(bool condition, const char* expr, const char* file, int line) {
    if (condition) return;
    std::fprintf(stderr, "CHECK FAILED: %s (%s:%d)\n", expr, file, line);
    std::exit(1);
}
#define CHECK(cond) Check((cond), #cond, __FILE__, __LINE__)

std::vector<float> MakeSeq(int start, int count) {
    std::vector<float> v(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i) v[static_cast<size_t>(i)] = static_cast<float>(start + i);
    return v;
}

void TestBasicWriteDrain() {
    RingBuffer rb(10);
    auto data = MakeSeq(0, 5);
    rb.Write(data.data(), data.size());

    float out[10] = {};
    size_t n = rb.Drain(out, 10);
    CHECK(n == 5);
    for (int i = 0; i < 5; ++i) CHECK(out[i] == static_cast<float>(i));

    printf("TestBasicWriteDrain OK\n");
}

void TestChunkedDrain() {
    RingBuffer rb(10);
    auto data = MakeSeq(0, 8);
    rb.Write(data.data(), data.size());

    float out[10] = {};
    size_t n1 = rb.Drain(out, 3);
    CHECK(n1 == 3);
    for (int i = 0; i < 3; ++i) CHECK(out[i] == static_cast<float>(i));

    size_t n2 = rb.Drain(out, 10);
    CHECK(n2 == 5);
    for (int i = 0; i < 5; ++i) CHECK(out[i] == static_cast<float>(i + 3));

    printf("TestChunkedDrain OK\n");
}

void TestExactFitNoOverrun() {
    // unreadForDrain_ + count landing exactly on capacity must NOT trigger
    // the overrun cursor-snap - it's a boundary the ">" check needs to get
    // right in both directions.
    RingBuffer rb(10);
    auto data1 = MakeSeq(0, 5);
    rb.Write(data1.data(), data1.size());
    auto data2 = MakeSeq(5, 5);
    rb.Write(data2.data(), data2.size());

    float out[10] = {};
    size_t n = rb.Drain(out, 10);
    CHECK(n == 10);
    for (int i = 0; i < 10; ++i) CHECK(out[i] == static_cast<float>(i));

    printf("TestExactFitNoOverrun OK\n");
}

void TestDrainSideOverrun() {
    // Writer outpaces the drain reader by more than capacity: the oldest
    // undrained sample gets overwritten before anyone read it, so the drain
    // cursor must snap forward instead of replaying stale/overwritten data.
    RingBuffer rb(10);
    auto data1 = MakeSeq(0, 5);
    rb.Write(data1.data(), data1.size()); // unreadForDrain_ = 5, values 0..4
    auto data2 = MakeSeq(5, 6);
    rb.Write(data2.data(), data2.size()); // 5+6 > 10 -> overrun, oldest unread (0) is lost

    float out[10] = {};
    size_t n = rb.Drain(out, 10);
    CHECK(n == 10);
    for (int i = 0; i < 10; ++i) CHECK(out[i] == static_cast<float>(i + 1)); // 1..10, not 0..9

    printf("TestDrainSideOverrun OK\n");
}

void TestPeekAndDrainAreIndependent() {
    RingBuffer rb(10);
    auto data = MakeSeq(0, 6);
    rb.Write(data.data(), data.size());

    float peekOut[10] = {};
    size_t peekN = rb.ReadLatest(peekOut, 4);
    CHECK(peekN == 4);
    for (int i = 0; i < 4; ++i) CHECK(peekOut[i] == static_cast<float>(i + 2)); // last 4 of 0..5

    float drainOut[10] = {};
    size_t drainN = rb.Drain(drainOut, 10);
    CHECK(drainN == 6); // peeking must not have consumed anything from the drain cursor
    for (int i = 0; i < 6; ++i) CHECK(drainOut[i] == static_cast<float>(i));

    printf("TestPeekAndDrainAreIndependent OK\n");
}

void TestWraparoundDrain() {
    RingBuffer rb(6);
    auto data1 = MakeSeq(0, 4);
    rb.Write(data1.data(), data1.size());

    float tmp[6] = {};
    rb.Drain(tmp, 4); // readPos_ and writePos_ both land at index 4

    auto data2 = MakeSeq(4, 4); // wraps: writes land at indices 4,5,0,1
    rb.Write(data2.data(), data2.size());

    float out[6] = {};
    size_t n = rb.Drain(out, 6);
    CHECK(n == 4);
    for (int i = 0; i < 4; ++i) CHECK(out[i] == static_cast<float>(i + 4));

    printf("TestWraparoundDrain OK\n");
}

void TestRepeatedOverrunStaysConsistent() {
    RingBuffer rb(4);
    for (int batch = 0; batch < 5; ++batch) {
        auto data = MakeSeq(batch * 3, 3);
        rb.Write(data.data(), data.size());
    }

    float out[4] = {};
    size_t n = rb.Drain(out, 4);
    // Last write was [12,13,14]; capacity 4, so the last 4 values written
    // overall are [11,12,13,14].
    CHECK(n == 4);
    for (int i = 0; i < 4; ++i) CHECK(out[i] == static_cast<float>(i + 11));

    printf("TestRepeatedOverrunStaysConsistent OK\n");
}

void TestReset() {
    RingBuffer rb(10);
    auto data = MakeSeq(0, 6);
    rb.Write(data.data(), data.size());

    float peekOut[10] = {};
    CHECK(rb.ReadLatest(peekOut, 10) == 6); // sanity: data is there before Reset

    rb.Reset();

    float out[10] = {};
    CHECK(rb.ReadLatest(out, 10) == 0);
    CHECK(rb.Drain(out, 10) == 0);

    // Buffer must be fully usable again after Reset(), not just empty.
    auto data2 = MakeSeq(100, 3);
    rb.Write(data2.data(), data2.size());
    CHECK(rb.Drain(out, 10) == 3);
    for (int i = 0; i < 3; ++i) CHECK(out[i] == static_cast<float>(i + 100));

    printf("TestReset OK\n");
}

} // namespace

int main() {
    TestBasicWriteDrain();
    TestChunkedDrain();
    TestExactFitNoOverrun();
    TestDrainSideOverrun();
    TestPeekAndDrainAreIndependent();
    TestWraparoundDrain();
    TestRepeatedOverrunStaysConsistent();
    TestReset();

    printf("\nAll RingBuffer tests passed.\n");
    return 0;
}
