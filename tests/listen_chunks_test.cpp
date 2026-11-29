// Host test for src/listen_chunks.h, the streaming uploader's arithmetic.
//   g++ -std=c++17 -Isrc tests/listen_chunks_test.cpp -o /tmp/listen_chunks && /tmp/listen_chunks
#include "listen_chunks.h"
#include <cstdio>
#include <cstdlib>

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { ++fails; std::printf("FAIL line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

int main() {
    using namespace listen_chunks;
    CHECK(start(0) == 0 && start(PREROLL - 1) == 0 && start(PREROLL + 480) == 480, "pre-roll clamps at the buffer's start");
    CHECK(next(0, CHUNK - 1) == 0, "under 400 ms waits");
    CHECK(next(0, CHUNK) == CHUNK && next(100, 100 + CHUNK + 30) == CHUNK + 30, "400 ms or a little more goes in one");
    CHECK(next(0, 10 * RATE) == MAX_CHUNK && MAX_CHUNK * 2 <= 64000, "catching up stays under Dave's chunk cap");
    CHECK(tail(1000, 900) == 0 && tail(900, 1000) == 100, "tail");
    // A recorder writing 30 ms frames and an uploader that looks in at uneven moments: the
    // chunks and the tail cover [start, end) exactly once, in order, whatever the timing.
    for (int seed = 1; seed <= 200; ++seed) {
        std::srand(seed);
        const int firstLoud = (std::rand() % 40) * 480;
        const int s = start(firstLoud);
        const int frames = 60 + std::rand() % 400;        // 1.8 to 14 s
        int recorded = 0, sent = s, chunks = 0;
        long covered = 0;
        for (int f = 0; f < frames; ++f) {
            recorded += 480;
            if (recorded <= s) continue;
            if (std::rand() % 3 == 0) {                    // the uploader is free now
                const int k = next(sent, recorded);
                CHECK(k == 0 || (k >= CHUNK && k <= MAX_CHUNK && sent + k <= recorded), "chunk bounds seed %d", seed);
                sent += k; covered += k; chunks += k > 0;
            }
        }
        // The question's trimmed end: anywhere from the stream's start to all of it.
        const int end = s + std::rand() % (recorded - s + 1);
        const int t = tail(sent, end);
        covered += t;
        CHECK(covered == (sent > end ? sent - s : end - s), "coverage seed %d", seed);
        CHECK(sent + t >= end, "nothing before the end is left out, seed %d", seed);
        (void)chunks;
    }
    if (fails) { std::printf("%d failure(s)\n", fails); return 1; }
    std::printf("PASS: pre-roll, chunk sizes, catch-up cap, tail, coverage over 200 random timings\n");
    return 0;
}
