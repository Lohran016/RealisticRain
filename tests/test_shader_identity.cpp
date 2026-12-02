#include "test_framework.h"

#include <cstring>
#include <string>
#include <vector>

#include "simulation/shader_identity.h"

using namespace rr::sim;

namespace {

// A DXBC container's first bytes: the magic, a digest of 16 bytes, then whatever follows.
std::vector<unsigned char> Blob(unsigned char first, std::size_t size = 64) {
    std::vector<unsigned char> b(size, 0);
    std::memcpy(b.data(), "DXBC", 4);
    for (int i = 0; i < 16 && 4 + static_cast<std::size_t>(i) < size; ++i) b[4 + static_cast<std::size_t>(i)] = static_cast<unsigned char>(first + i);
    return b;
}

} // namespace

RR_TEST(ShaderIdentity_DigestIsTheContainersOwn) {
    // The key is the 16 bytes at offset 4 of the DXBC container - the same for the same compiled shader on every device.
    const std::vector<unsigned char> a = Blob(0x10), again = Blob(0x10, 400), other = Blob(0x11);
    ShaderDigest da, db, dc;
    RR_CHECK(DxbcDigest(a.data(), a.size(), da));
    RR_CHECK(DxbcDigest(again.data(), again.size(), db)); // (what follows the header does not enter: the compiler's digest already covers it)
    RR_CHECK(DxbcDigest(other.data(), other.size(), dc));
    RR_CHECK(da == db);
    RR_CHECK(!(da == dc));
    RR_CHECK_EQ(DigestText(da), std::string("101112131415161718191a1b1c1d1e1f"));
    // Not a container: too short, another magic, no bytes at all, a digest of zeros.
    ShaderDigest d;
    RR_CHECK(!DxbcDigest(a.data(), 19, d));
    RR_CHECK(!DxbcDigest(nullptr, 64, d));
    std::vector<unsigned char> spirv = a;
    spirv[0] = 0x03;
    RR_CHECK(!DxbcDigest(spirv.data(), spirv.size(), d));
    std::vector<unsigned char> zeros(64, 0);
    std::memcpy(zeros.data(), "DXBC", 4);
    RR_CHECK(!DxbcDigest(zeros.data(), zeros.size(), d));
    RR_CHECK(!d);
}

RR_TEST(ShaderIdentity_DigestTextRoundTrip) {
    const std::vector<unsigned char> a = Blob(0xa7);
    ShaderDigest d, back;
    RR_CHECK(DxbcDigest(a.data(), a.size(), d));
    const std::string text = DigestText(d);
    RR_CHECK_EQ(text.size(), std::size_t{32});
    RR_CHECK(ParseDigest(text, back));
    RR_CHECK(back == d);
    std::string upper = text;
    for (char& c : upper)
        if (c >= 'a' && c <= 'f') c = static_cast<char>(c - 'a' + 'A');
    RR_CHECK(ParseDigest(upper, back));
    RR_CHECK(back == d);
    RR_CHECK(!ParseDigest(text.substr(0, 31), back));
    RR_CHECK(!ParseDigest(text + "0", back));
    std::string bad = text;
    bad[5] = 'g';
    RR_CHECK(!ParseDigest(bad, back));
}

RR_TEST(ShaderIdentity_TableLearnsOnceAndKeepsWhatItLearnt) {
    ShaderDigest drops, other;
    const std::vector<unsigned char> a = Blob(0x20), b = Blob(0x40);
    RR_CHECK(DxbcDigest(a.data(), a.size(), drops));
    RR_CHECK(DxbcDigest(b.data(), b.size(), other));
    GameShaderTable table;
    RR_CHECK(table.Kind(drops) == GameShader::Unknown);
    RR_CHECK(table.Learn(drops, GameShader::Raindrops, "eurotrucks2 1.62.3.3")); // new: worth a log line and a save
    RR_CHECK(!table.Learn(drops, GameShader::Raindrops, "eurotrucks2 1.62.3.3")); // known: nothing to say
    RR_CHECK(table.Kind(drops) == GameShader::Raindrops);
    RR_CHECK(table.Kind(other) == GameShader::Unknown);
    // Nothing is learnt of no digest or of no kind.
    RR_CHECK(!table.Learn(ShaderDigest{}, GameShader::Raindrops, "x"));
    RR_CHECK(!table.Learn(other, GameShader::Unknown, "x"));
    RR_CHECK(table.Kind(ShaderDigest{}) == GameShader::Unknown);
    // Built-in entries are not written to the player's file; learnt ones are, and read back by another table.
    RR_CHECK(table.Learn(other, GameShader::Raindrops, "amtrucks 1.62.2.2", true));
    const std::string text = table.Serialize();
    RR_CHECK_EQ(text, std::string("raindrops ") + DigestText(drops) + " eurotrucks2 1.62.3.3\n");
    GameShaderTable second;
    RR_CHECK_EQ(second.Load(text), 1);
    RR_CHECK(second.Kind(drops) == GameShader::Raindrops);
    RR_CHECK(second.Kind(other) == GameShader::Unknown);
}

RR_TEST(ShaderIdentity_BuiltInDigestsAreReadableAndApart) {
    // Every built-in digest parses and is taken once; none is written to the player's file; what the player's file brings
    // of the same digests adds nothing, and a learnt digest stands beside them.
    GameShaderTable table;
    const int builtIn = table.LearnBuiltIn();
    RR_CHECK(builtIn >= 1);
    RR_CHECK_EQ(table.Entries().size(), static_cast<std::size_t>(builtIn));
    RR_CHECK_EQ(table.LearnBuiltIn(), 0);
    for (const GameShaderTable::Entry& e : table.Entries()) {
        RR_CHECK(e.builtIn);
        RR_CHECK(static_cast<bool>(e.digest));
        RR_CHECK(e.kind != GameShader::Unknown);
        RR_CHECK(table.Kind(e.digest) == e.kind);
        RR_CHECK(!e.game.empty());
    }
    RR_CHECK(table.Serialize().empty());
    const std::string same = std::string("raindrops ") + DigestText(table.Entries()[0].digest) + " eurotrucks2 1.62.3.3\n";
    RR_CHECK_EQ(table.Load(same), 0);
    ShaderDigest learnt;
    const std::vector<unsigned char> a = Blob(0x77);
    RR_CHECK(DxbcDigest(a.data(), a.size(), learnt));
    RR_CHECK(table.Learn(learnt, GameShader::Raindrops, "amtrucks 1.62.2.2"));
    RR_CHECK_EQ(table.Serialize(), std::string("raindrops ") + DigestText(learnt) + " amtrucks 1.62.2.2\n");
}

RR_TEST(ShaderIdentity_TableLoadSkipsWhatItCannotRead) {
    ShaderDigest d1, d2;
    const std::vector<unsigned char> a = Blob(0x31), b = Blob(0x52);
    RR_CHECK(DxbcDigest(a.data(), a.size(), d1));
    RR_CHECK(DxbcDigest(b.data(), b.size(), d2));
    const std::string text = "# the game's shaders learnt on this PC\r\n"
                             "raindrops " + DigestText(d1) + " eurotrucks2 1.62.3.3\r\n"
                             "\r\n"
                             "glassy " + DigestText(d2) + " eurotrucks2\r\n"     // a kind this build does not know
                             "raindrops 1234 eurotrucks2\r\n"                      // no digest
                             "raindrops " + DigestText(d1) + " eurotrucks2\r\n"    // a second time
                             "raindrops " + DigestText(d2) + "\r\n";               // no game named
    GameShaderTable table;
    RR_CHECK_EQ(table.Load(text), 2);
    RR_CHECK(table.Kind(d1) == GameShader::Raindrops);
    RR_CHECK(table.Kind(d2) == GameShader::Raindrops);
    RR_CHECK_EQ(table.Entries().size(), std::size_t{2});
    RR_CHECK_EQ(table.Entries()[0].game, std::string("eurotrucks2 1.62.3.3"));
    RR_CHECK(table.Entries()[1].game.empty());
}
