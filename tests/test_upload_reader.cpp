#include "test_framework.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "simulation/upload_reader.h"

using namespace rr::sim;

namespace {

// A reversed-Z perspective matrix as the game stores it (row major, infinite far plane), 16:9.
void Plant(float* m, double fovDeg) {
    std::memset(m, 0, 16 * sizeof(float));
    const double ys = 1.0 / std::tan(fovDeg * 3.14159265358979 / 360.0);
    m[0] = static_cast<float>(ys / (16.0 / 9.0));
    m[5] = static_cast<float>(ys);
    m[11] = 1.0f;
    m[14] = 0.2f;
}

// Values that never look like a matrix (no exact 1 anywhere).
std::vector<float> Noise(std::size_t count, std::size_t lead) {
    std::vector<float> v(count + lead);
    std::uint32_t s = 12345u;
    for (float& f : v) {
        s = s * 1664525u + 1013904223u;
        f = 0.2f + 0.7f * static_cast<float>(s >> 8) / 16777216.0f;
    }
    return v;
}

double Deg(const ProjectionInfo& p) { return 2.0 * std::atan(p.tanHalfFovY) * 360.0 / (2.0 * 3.14159265358979); }

} // namespace

RR_TEST(StreamCopy_CopiesAnyAlignmentAndLength) {
    std::vector<unsigned char> src(70100), dst(70100 + 32);
    for (std::size_t i = 0; i < src.size(); ++i) src[i] = static_cast<unsigned char>((i * 131u + 7u) >> 2);
    const std::size_t lengths[] = {0, 1, 15, 16, 17, 63, 64, 65, 127, 1000, 65536, 70000};
    for (std::size_t offset = 0; offset < 18; ++offset)
        for (std::size_t length : lengths) {
            std::memset(dst.data(), 0xEE, dst.size());
            StreamCopy(dst.data() + 3, src.data() + offset, length);
            RR_CHECK(std::memcmp(dst.data() + 3, src.data() + offset, length) == 0);
            RR_CHECK(dst[2] == 0xEE && dst[3 + length] == 0xEE); // nothing written around it
        }
}

// Every matrix the plain search finds, the reader finds at the same place - those across the 64 KB pieces' seams and the last
// one of the upload too -, having copied no more than the piece after the last one found.
RR_TEST(UploadReader_FindsWhatThePlainSearchFinds) {
    const std::size_t count = UploadReader::kChunk * 3 + 40;
    const std::size_t places[] = {0, 100, UploadReader::kChunk - 8, UploadReader::kChunk + 16, 2 * UploadReader::kChunk - 4, 2 * UploadReader::kChunk + 20, count - 16};
    for (std::size_t lead = 0; lead < 2; ++lead) { // the source 16-byte aligned or 4 bytes off
        std::vector<float> data = Noise(count, lead);
        float* base = data.data() + lead;
        int k = 0;
        for (std::size_t at : places) Plant(base + at, 30.0 + 5.0 * k++);
        std::vector<std::size_t> plain, read;
        std::vector<double> plainFov, readFov;
        ProjectionInfo q;
        for (std::size_t pos = 0; pos + 16 <= count;) {
            const long long at = FindProjection(base + pos, count - pos, 16.0 / 9.0, q);
            if (at < 0) break;
            plain.push_back(pos + static_cast<std::size_t>(at));
            plainFov.push_back(Deg(q));
            pos = plain.back() + 4;
        }
        UploadReader rd(base, count * sizeof(float));
        for (std::size_t pos = 0; pos + 16 <= count;) {
            const long long at = rd.Find(pos, count, 16.0 / 9.0, q);
            if (at < 0) break;
            read.push_back(static_cast<std::size_t>(at));
            readFov.push_back(Deg(q));
            if (read.size() == 2) RR_CHECK(rd.Copied() <= UploadReader::kChunk); // the first two lie in the first piece
            pos = read.back() + 4;
        }
        RR_CHECK(plain.size() == std::size(places));
        RR_CHECK(read == plain);
        for (std::size_t i = 0; i < read.size() && i < plain.size(); ++i) RR_CHECK_NEAR(readFov[i], plainFov[i], 1e-9);
        for (std::size_t i = 0; i < read.size(); ++i) RR_CHECK_NEAR(readFov[i], 30.0 + 5.0 * static_cast<double>(i), 1e-3);
    }
}

// Ordinary memory (the plugin's shadow of the game's buffer, 2026-11-12): read where it lies - the same matrices at the same places,
// nothing copied, and the windows and the whole upload are the data itself.
RR_TEST(UploadReader_ReadsOrdinaryMemoryInPlace) {
    const std::size_t count = UploadReader::kChunk * 2 + 40;
    std::vector<float> data = Noise(count, 0);
    Plant(data.data() + 100, 35.0);
    Plant(data.data() + UploadReader::kChunk - 8, 45.0); // across the 64 KB seam of the copying reader
    Plant(data.data() + count - 16, 55.0);
    ProjectionInfo q;
    UploadReader copying(data.data(), count * sizeof(float));
    UploadReader direct(data.data(), count * sizeof(float), true);
    for (std::size_t pos = 0;;) {
        ProjectionInfo a, b;
        const long long x = copying.Find(pos, count, 16.0 / 9.0, a), y = direct.Find(pos, count, 16.0 / 9.0, b);
        RR_CHECK(x == y);
        if (x < 0 || y < 0) break;
        RR_CHECK_NEAR(Deg(a), Deg(b), 1e-9);
        pos = static_cast<std::size_t>(x) + 4;
    }
    RR_CHECK(direct.Copied() == 0);
    RR_CHECK(direct.Find(0, 100 + 15, 16.0 / 9.0, q) == -1); // the limit holds as for the copying reader
    RR_CHECK(direct.At(100) == data.data() + 100);
    RR_CHECK(direct.At(count - 15) == nullptr);
    std::size_t n = 4608;
    RR_CHECK(direct.Window(count - 100, n) == data.data() + count - 100 && n == 100);
    n = 32;
    direct.Window(count + 5, n);
    RR_CHECK(n == 0);
    RR_CHECK(direct.All() == data.data());
    RR_CHECK(direct.Copied() == 0);
}

RR_TEST(UploadReader_StopsAtTheLimitAndReadsAKnownPlace) {
    const std::size_t count = UploadReader::kChunk * 2;
    std::vector<float> data = Noise(count, 0);
    Plant(data.data() + 400, 40.0);
    Plant(data.data() + UploadReader::kChunk + 8, 50.0);
    ProjectionInfo q;
    {
        UploadReader rd(data.data(), count * sizeof(float));
        RR_CHECK(rd.Find(0, 400 + 15, 16.0 / 9.0, q) == -1); // the matrix ends past the limit
        RR_CHECK(rd.Find(0, 400 + 16, 16.0 / 9.0, q) == 400);
        RR_CHECK(rd.Find(404, UploadReader::kChunk, 16.0 / 9.0, q) == -1);
        RR_CHECK(rd.Copied() <= UploadReader::kChunk);
    }
    {
        // A known place is read without copying the upload up to it.
        UploadReader rd(data.data(), count * sizeof(float));
        const float* m = rd.At(UploadReader::kChunk + 8);
        RR_CHECK(m != nullptr && rd.Copied() == 0);
        RR_CHECK(m && DecodeProjection(m, 16.0 / 9.0, q));
        RR_CHECK_NEAR(Deg(q), 50.0, 1e-3);
        RR_CHECK(rd.At(count - 15) == nullptr);
        // A window around it: those floats, cut at the upload's end.
        std::size_t n = 64;
        const float* win = rd.Window(UploadReader::kChunk, n);
        RR_CHECK(n == 64 && rd.Copied() == 0 && std::memcmp(win, data.data() + UploadReader::kChunk, 64 * sizeof(float)) == 0);
        RR_CHECK(FindProjection(win, n, 16.0 / 9.0, q) == 8);
        n = 4608;
        win = rd.Window(count - 100, n);
        RR_CHECK(n == 100 && std::memcmp(win, data.data() + count - 100, 100 * sizeof(float)) == 0);
        n = 32;
        rd.Window(count + 5, n);
        RR_CHECK(n == 0);
        RR_CHECK(std::memcmp(rd.All(), data.data(), count * sizeof(float)) == 0);
    }
}
