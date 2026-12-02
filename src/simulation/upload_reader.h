#pragma once
// The game's constant uploads, read through a copy.
//
// The camera's projection is found in the constants the game writes for its draws (projection_finder.h), inside the game's own
// Map/Unmap of a 2 MB buffer. Memory mapped for writing may be write-combined: stores to it are batched, but an ordinary load
// from it goes to the memory bus every time, uncached - and a matrix search loads two to four floats at every 16 bytes, over
// megabytes of it in a scanned frame. On the GPU the plugin was developed on (an RTX 5070) that memory is ordinary and a megabyte
// is searched in 0.25 ms. A player's log of 2026-11-09 from an RX 6800 XT (plugin 0.1.2, TruckersMP, 2560x1440, 11 constant
// uploads in a scanned frame) shows frames of 200 to 930 ms with the plugin's own measured work at 0.4 ms of each, on every
// quality setting; the searches, whose time that version did not report, are the one part of the plugin that depends on what
// that memory is. Not measured on such a card.
//
// So the mapped memory is never searched as it is: it is copied with streaming loads (MOVNTDQA: a whole cache line of
// write-combined memory in one go; an ordinary aligned load on ordinary memory), 64 KB at a time and only as far as a search
// goes, and the copy is searched. A matrix at a known place is read with one 64-byte copy.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include <intrin.h>
#include <smmintrin.h>

#include "simulation/projection_finder.h"

namespace rr::sim {

inline bool HasStreamingLoad() {
    static const bool has = [] {
        int r[4];
        __cpuid(r, 1);
        return (r[2] & (1 << 19)) != 0; // SSE4.1
    }();
    return has;
}

// What the reading takes out of the game's mapped memory (diagnostics; the log's Performance line): the bytes copied since the
// last report, and, of the copies of 16 KB and over, their bytes and their time - the memory's own reading speed. A player's log
// of 2026-11-11 (Radeon RX 7700 XT, Ryzen 7 5700X) showed 5.4 to 6.6 ms a frame in this reading against 0.05 ms where the plugin
// is developed, and could not tell how much was read nor how fast.
inline std::atomic<std::uint64_t> g_uploadBytes{0};
inline std::atomic<std::uint64_t> g_uploadTimedBytes{0}, g_uploadTimedNs{0};

// Copies `bytes` from memory that may be write-combined to ordinary memory.
inline void StreamCopy(void* dst, const void* src, std::size_t bytes) {
    auto* d = static_cast<unsigned char*>(dst);
    auto* s = static_cast<const unsigned char*>(src);
    if (HasStreamingLoad() && bytes >= 64) {
        const std::size_t head = (16 - (reinterpret_cast<std::uintptr_t>(s) & 15)) & 15; // streaming loads need 16-byte alignment
        if (head != 0) {
            std::memcpy(d, s, head);
            d += head;
            s += head;
            bytes -= head;
        }
        for (; bytes >= 64; bytes -= 64, s += 64, d += 64) {
            const __m128i a = _mm_stream_load_si128(reinterpret_cast<const __m128i*>(s));
            const __m128i b = _mm_stream_load_si128(reinterpret_cast<const __m128i*>(s + 16));
            const __m128i c = _mm_stream_load_si128(reinterpret_cast<const __m128i*>(s + 32));
            const __m128i e = _mm_stream_load_si128(reinterpret_cast<const __m128i*>(s + 48));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(d), a);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(d + 16), b);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(d + 32), c);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(d + 48), e);
        }
        for (; bytes >= 16; bytes -= 16, s += 16, d += 16)
            _mm_storeu_si128(reinterpret_cast<__m128i*>(d), _mm_stream_load_si128(reinterpret_cast<const __m128i*>(s)));
    }
    if (bytes != 0) std::memcpy(d, s, bytes);
}

// One upload's data (floats), copied as far as it has been asked for. The copy lives in a buffer of the calling thread, reused
// from upload to upload: one reader at a time per thread.
// `ordinary`: the data lies in ordinary (cached) memory - the plugin's shadow of the game's buffer (hooks::SetConstantShadow)
// or the game's own memory of an UpdateSubresource -, read where it is, nothing copied.
class UploadReader {
public:
    static constexpr std::size_t kChunk = 16384; // floats copied at a time: 64 KB

    UploadReader(const void* data, std::size_t bytes, bool ordinary = false)
        : src_(static_cast<const float*>(data)), count_(bytes / sizeof(float)), direct_(ordinary) {
        if (direct_) have_ = count_;
    }

    std::size_t Count() const { return count_; }
    std::size_t Copied() const { return direct_ ? 0 : have_; } // floats copied so far

    // The first projection matrix at `pos` or after it that ends before `limit` (floats from the upload's start; positions are
    // tried every 4 floats from `pos`, as FindProjection does): its offset from the upload's start, or -1.
    long long Find(std::size_t pos, std::size_t limit, double aspect, ProjectionInfo& out) {
        limit = std::min(limit, count_);
        while (pos + 16 <= limit) {
            if (pos + 16 > std::min(have_, limit)) { // nothing copied to try at `pos`: the next piece
                if (have_ >= limit) break;
                Upto(std::min(limit, std::max(have_, pos) + kChunk));
                continue;
            }
            const std::size_t end = std::min(have_, limit);
            const long long at = FindProjection(Data() + pos, end - pos, aspect, out);
            if (at >= 0) return static_cast<long long>(pos) + at;
            pos += ((end - pos - 16) / 4 + 1) * 4; // the first position not tried: a matrix may lie across the pieces' seam
        }
        return -1;
    }

    // The 16 floats at `offset`; null past the upload's end.
    const float* At(std::size_t offset) {
        if (offset + 16 > count_) return nullptr;
        if (offset + 16 <= have_) return Data() + offset;
        std::memcpy(m16_, src_ + offset, sizeof(m16_));
        g_uploadBytes.fetch_add(sizeof(m16_), std::memory_order_relaxed);
        return m16_;
    }

    // A copy of the `floats` floats from `pos` on (fewer at the upload's end; `floats` says how many), for a search around a
    // known place without copying the upload up to it. It stands until this thread's next call.
    const float* Window(std::size_t pos, std::size_t& floats) {
        thread_local std::vector<float> win;
        floats = pos < count_ ? std::min(floats, count_ - pos) : 0;
        if (direct_) return floats != 0 ? src_ + pos : src_;
        if (win.size() < floats + 16) win.resize(floats + 16);
        if (floats != 0) Copy(win.data(), src_ + pos, floats * sizeof(float));
        return win.data();
    }

    // The whole upload.
    const float* All() {
        Upto(count_);
        return Data();
    }

private:
    static std::vector<float>& Scratch() {
        thread_local std::vector<float> v;
        return v;
    }
    const float* Data() const { return direct_ ? src_ : Scratch().data(); }
    void Upto(std::size_t floats) {
        if (direct_) return; // (all of it is there)
        floats = std::min(floats, count_);
        if (floats <= have_) return;
        std::vector<float>& v = Scratch();
        if (v.size() < count_) v.resize(count_);
        Copy(v.data() + have_, src_ + have_, (floats - have_) * sizeof(float));
        have_ = floats;
    }
    // A streaming copy out of the mapped memory, counted (and timed from 16 KB up).
    static void Copy(void* dst, const void* src, std::size_t bytes) {
        g_uploadBytes.fetch_add(bytes, std::memory_order_relaxed);
        if (bytes < 16384) {
            StreamCopy(dst, src, bytes);
            return;
        }
        const auto t0 = std::chrono::steady_clock::now();
        StreamCopy(dst, src, bytes);
        const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
        g_uploadTimedBytes.fetch_add(bytes, std::memory_order_relaxed);
        g_uploadTimedNs.fetch_add(static_cast<std::uint64_t>(ns > 0 ? ns : 0), std::memory_order_relaxed);
    }

    const float* src_;
    std::size_t count_, have_ = 0;
    bool direct_ = false;
    float m16_[16];
};

} // namespace rr::sim
