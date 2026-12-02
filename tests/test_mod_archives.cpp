#include "test_framework.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "game/city_hash.h"
#include "game/folder_archive.h"
#include "game/hashfs_archive.h"
#include "game/zip_archive.h"
#include "mod_archive_builders.h"

using namespace rr::game;

namespace {

std::string Names(const std::vector<ArchiveEntry>& list) {
    std::string out;
    for (const ArchiveEntry& e : list) out += (out.empty() ? "" : ",") + e.name + (e.directory ? "/" : "");
    return out;
}

ByteSource Source(std::string bytes) { return MemorySource(std::make_shared<const std::string>(std::move(bytes))); }

const std::map<std::string, std::string> kFiles = {
    {"manifest.sii", "SiiNunit\n{\nmod_package : .package_name\n{\n}\n}\n"},
    {"def/vehicle/truck/mod_truck/data.sii", "SiiNunit { }"},
    {"def/vehicle/truck/mod_truck/cabin/high_roof.sii", std::string(3000, 'c')},
    {"def/vehicle/truck_dealer/test/mod.sii", "config"},
    {"vehicle/truck/mod_truck/cabin.pmd", std::string(70000, '\x01')},
};

} // namespace

// CityHash64 v1.0.3 against values computed by an independent port (Python) that finds the paths of real HashFS archives;
// one per length class of the hash (0, 1-3, 4-8, 9-16, 17-32, 33-64, > 64 bytes).
RR_TEST(CityHash_KnownValues) {
    struct Case {
        const char* text;
        std::uint64_t hash;
    };
    static constexpr Case kCases[] = {
        {"", 0x9ae16a3b2f90404full},
        {"a", 0x2420662cd003acfaull},
        {"abc", 0x3a912f483a4ece31ull},
        {"abcdefgh", 0x4382a8d0fe8edb17ull},
        {"manifest.sii", 0xb97fff7ce7377c95ull},
        {"def/vehicle/truck", 0x8e71097578bca5e6ull},
        {"def/vehicle/truck_dealer/scania/s113.sii", 0x46bd3eeabc9dd6b0ull},
        {"def/vehicle/truck/mod_truck/accessory/trlr_cables/stock.sii", 0x694177137fe7066full},
        {"vehicle/truck/upgrade/interior_decors/toyhang/fastening_hanger_long_name.pmd", 0x2db48efe4c2d22dbull},
        {"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef012",
         0xc7f07832aca44c8cull},
    };
    for (const Case& c : kCases) {
        const std::uint64_t h = CityHash64(c.text);
        if (h != c.hash) std::printf("    %s: %016llx\n", c.text, static_cast<unsigned long long>(h));
        RR_CHECK_EQ(h, c.hash);
    }
}

RR_TEST(ZipArchive_StoredDeflatedAndFolders) {
    std::vector<rrtest::ZipItem> items;
    for (const auto& [name, data] : kFiles) items.push_back({name, data, data.size() > 100});
    items.push_back({"def/vehicle/empty_dir/", "", false});
    items.push_back({"Def\\Vehicle\\Truck_Used\\Odd.SII", "backslashes", false}); // a Windows packer's spelling
    for (const std::string& front : {std::string(), std::string(777, 'S')}) {
        std::string why;
        auto zip = OpenZipArchive(Source(rrtest::BuildZip(items, front)), &why);
        RR_CHECK(zip != nullptr);
        if (!zip) {
            std::printf("    %s\n", why.c_str());
            continue;
        }
        RR_CHECK_EQ(std::string(zip->Kind()), std::string("zip"));
        RR_CHECK_EQ(zip->EntryCount(), items.size());
        std::vector<ArchiveEntry> list;
        RR_CHECK(zip->List("", list));
        RR_CHECK_EQ(Names(list), std::string("def/,manifest.sii,vehicle/"));
        RR_CHECK(zip->List("def/vehicle", list));
        RR_CHECK_EQ(Names(list), std::string("empty_dir/,truck/,truck_dealer/,Truck_Used/"));
        RR_CHECK(zip->List("/DEF/vehicle/", list)); // any case, slashes around
        RR_CHECK(zip->List("def/vehicle/empty_dir", list) && list.empty());
        RR_CHECK(!zip->List("def/nothing", list));
        for (const auto& [name, data] : kFiles) {
            const ReadResult r = zip->Read(name, 1 << 20);
            RR_CHECK(r.ok());
            RR_CHECK(r.data == data);
            RR_CHECK(zip->Exists(name));
        }
        RR_CHECK(zip->Read("def/vehicle/truck_used/odd.sii", 100).data == "backslashes");
        RR_CHECK(!zip->Exists("def/vehicle/truck"));         // a folder
        RR_CHECK(zip->Read("nothing.sii", 100).status == ReadStatus::Missing);
        RR_CHECK(zip->Read("vehicle/truck/mod_truck/cabin.pmd", 1000).status == ReadStatus::TooBig);
    }
}

RR_TEST(ZipArchive_RejectsWhatItCannotRead) {
    std::string why;
    RR_CHECK(OpenZipArchive(Source("PK"), &why) == nullptr);
    RR_CHECK(OpenZipArchive(Source(std::string(4096, 'x')), &why) == nullptr);
    RR_CHECK(why.find("end of central directory") != std::string::npos);
    std::vector<rrtest::ZipItem> items = {{"a.sii", "plain", false}, {"b.sii", "secret", false, 1}, {"c.sii", "bzip", false, 0, 12}};
    std::string bytes = rrtest::BuildZip(items);
    auto zip = OpenZipArchive(Source(bytes), &why);
    RR_CHECK(zip != nullptr);
    if (zip) {
        RR_CHECK(zip->Read("a.sii", 100).ok());
        RR_CHECK(zip->Read("b.sii", 100).status == ReadStatus::Unsupported); // encrypted
        RR_CHECK(zip->Read("c.sii", 100).status == ReadStatus::Unsupported); // method 12
    }
    // a central directory cut short: the record count says more than there is
    std::string cut = bytes;
    rrtest::PatchLe(cut, cut.size() - 12, 9, 2);
    RR_CHECK(OpenZipArchive(Source(cut), &why) == nullptr);
    // the local header's data broken: the entry reads as Corrupt, the others still read
    std::vector<rrtest::ZipItem> two = {{"x.sii", std::string(500, 'x'), true}, {"y.sii", "y", false}};
    std::string broken = rrtest::BuildZip(two);
    broken[35] = '\xFF'; // x.sii's deflate stream (after the 30-byte header and the 5-byte name): an invalid block type
    zip = OpenZipArchive(Source(broken), &why);
    RR_CHECK(zip != nullptr);
    if (zip) {
        RR_CHECK(zip->Read("x.sii", 1000).status == ReadStatus::Corrupt);
        RR_CHECK(zip->Read("y.sii", 1000).ok());
    }
}

RR_TEST(HashFs_V1ListsReadsAndInflates) {
    for (const bool packed : {false, true}) {
        std::string why;
        auto arc = OpenHashFsArchive(Source(rrtest::BuildHashFsV1(kFiles, true, packed)), &why);
        RR_CHECK(arc != nullptr);
        if (!arc) {
            std::printf("    %s\n", why.c_str());
            continue;
        }
        RR_CHECK_EQ(std::string(arc->Kind()), std::string("hashfs v1"));
        std::vector<ArchiveEntry> list;
        RR_CHECK(arc->List("", list));
        RR_CHECK_EQ(Names(list), std::string("def/,manifest.sii,vehicle/"));
        RR_CHECK(arc->List("def/vehicle", list));
        RR_CHECK_EQ(Names(list), std::string("truck/,truck_dealer/"));
        RR_CHECK(arc->List("/def/vehicle/truck/mod_truck/", list));
        RR_CHECK_EQ(Names(list), std::string("cabin/,data.sii"));
        for (const auto& [name, data] : kFiles) {
            const ReadResult r = arc->Read(name, 1 << 20);
            RR_CHECK(r.ok() && r.data == data);
            RR_CHECK(arc->Exists(name));
        }
        RR_CHECK(!arc->Exists("def/vehicle"));
        RR_CHECK(arc->Read("missing.sii", 100).status == ReadStatus::Missing);
        RR_CHECK(arc->Read("vehicle/truck/mod_truck/cabin.pmd", 10).status == ReadStatus::TooBig);
    }
    // packed without directory entries: nothing lists, files still read by path
    auto bare = OpenHashFsArchive(Source(rrtest::BuildHashFsV1(kFiles, false, true)));
    RR_CHECK(bare != nullptr);
    if (bare) {
        std::vector<ArchiveEntry> list;
        RR_CHECK(!bare->List("", list));
        RR_CHECK(!bare->List("def/vehicle/truck", list));
        RR_CHECK(bare->Read("manifest.sii", 1000).ok());
    }
}

RR_TEST(HashFs_V2ListsAndReads) {
    for (const bool image : {false, true}) {
        std::string why;
        auto arc = OpenHashFsArchive(Source(rrtest::BuildHashFsV2(kFiles, image)), &why);
        RR_CHECK(arc != nullptr);
        if (!arc) {
            std::printf("    %s\n", why.c_str());
            continue;
        }
        RR_CHECK_EQ(std::string(arc->Kind()), std::string("hashfs v2"));
        std::vector<ArchiveEntry> list;
        RR_CHECK(arc->List("", list));
        RR_CHECK_EQ(Names(list), std::string("def/,manifest.sii,vehicle/"));
        RR_CHECK(arc->List("def/vehicle/truck/mod_truck", list));
        RR_CHECK_EQ(Names(list), std::string("cabin/,data.sii"));
        for (const auto& [name, data] : kFiles) {
            const ReadResult r = arc->Read(name, 1 << 20);
            RR_CHECK(r.ok() && r.data == data);
        }
    }
    std::string why;
    std::string bad = rrtest::BuildHashFsV2(kFiles);
    bad[4] = 3; // version 3
    RR_CHECK(OpenHashFsArchive(Source(bad), &why) == nullptr);
    bad = rrtest::BuildHashFsV2(kFiles);
    bad[8] = 'X'; // hash method
    RR_CHECK(OpenHashFsArchive(Source(bad), &why) == nullptr);
    RR_CHECK(OpenHashFsArchive(Source("PK\x03\x04 not hashfs at all"), &why) == nullptr);
}

// A plain folder: listed and read through the file system, never outside its root.
RR_TEST(FolderArchive_ListsAndReads) {
    namespace fs = std::filesystem;
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path root = fs::temp_directory_path() / ("rr_tests_folder_" + std::to_string(stamp));
    std::error_code ec;
    for (const auto& [name, data] : kFiles) {
        const fs::path p = root / fs::path(name);
        fs::create_directories(p.parent_path(), ec);
        std::ofstream(p, std::ios::binary).write(data.data(), static_cast<std::streamsize>(data.size()));
    }
    {
        auto arc = OpenFolderArchive(root);
        RR_CHECK(arc != nullptr);
        if (arc) {
            std::vector<ArchiveEntry> list;
            RR_CHECK(arc->List("def/vehicle", list));
            RR_CHECK_EQ(Names(list), std::string("truck/,truck_dealer/"));
            RR_CHECK(arc->Read("def/vehicle/truck/mod_truck/cabin/high_roof.sii", 1 << 20).data == kFiles.at("def/vehicle/truck/mod_truck/cabin/high_roof.sii"));
            RR_CHECK(arc->Exists("manifest.sii"));
            RR_CHECK(!arc->Exists("def/vehicle"));
            RR_CHECK(arc->Read("vehicle/truck/mod_truck/cabin.pmd", 10).status == ReadStatus::TooBig);
            RR_CHECK(arc->Read("../outside.sii", 10).status == ReadStatus::Missing);
            RR_CHECK(!arc->List("def/..", list));
        }
        RR_CHECK(OpenFolderArchive(root / "manifest.sii") == nullptr);
    }
    fs::remove_all(root, ec); // this test's own folder
}

// A plain (non-zip64) archive whose entry count is exactly 65535 puts 0xFFFF in the end record, as zip64 does: with no zip64
// locator it is read with the plain values.
RR_TEST(ZipArchive_PlainArchiveWith65535Entries) {
    std::vector<rrtest::ZipItem> items;
    items.reserve(65535);
    for (int k = 0; k < 65535; ++k) items.push_back({"d/f" + std::to_string(k) + ".sii", k % 7 ? "x" : "seven", false});
    for (const std::string& front : {std::string(), std::string(300, 'S')}) {
        std::string why;
        auto zip = OpenZipArchive(Source(rrtest::BuildZip(items, front)), &why);
        RR_CHECK(zip != nullptr);
        if (!zip) {
            std::printf("    %s\n", why.c_str());
            continue;
        }
        RR_CHECK_EQ(zip->EntryCount(), std::size_t{65535});
        RR_CHECK(zip->Read("d/f65533.sii", 100).data == "x");
        RR_CHECK(zip->Read("d/f7.sii", 100).data == "seven");
    }
    // 0xFFFF entries and an all-ones size, with no locator: a zip64 archive that lost its locator is still refused
    std::vector<rrtest::ZipItem> few = {{"a.sii", "a", false}};
    std::string cut = rrtest::BuildZip(few);
    rrtest::PatchLe(cut, cut.size() - 12, 0xFFFF, 2);
    rrtest::PatchLe(cut, cut.size() - 10, 0xFFFFFFFFu, 4);
    std::string why;
    RR_CHECK(OpenZipArchive(Source(cut), &why) == nullptr);
    RR_CHECK(why.find("zip64 locator") != std::string::npos);
}

// zip64 end records: found where the locator says, and, with data put in front of the archive (every recorded offset is short
// by its size), right before the locator.
RR_TEST(ZipArchive_Zip64WithAndWithoutPrependedData) {
    std::vector<rrtest::ZipItem> items;
    for (const auto& [name, data] : kFiles) items.push_back({name, data, data.size() > 100});
    for (const std::size_t front : {std::size_t{0}, std::size_t{1234}}) {
        const std::string frontBytes(front, 'S');
        std::string why;
        auto zip = OpenZipArchive(Source(rrtest::BuildZip64FromZip(rrtest::BuildZip(items, frontBytes), front)), &why);
        RR_CHECK(zip != nullptr);
        if (!zip) {
            std::printf("    front %zu: %s\n", front, why.c_str());
            continue;
        }
        RR_CHECK_EQ(zip->EntryCount(), items.size());
        for (const auto& [name, data] : kFiles) RR_CHECK(zip->Read(name, 1 << 20).data == data);
    }
}

namespace {

// A source that counts the bytes asked of it.
struct CountingSource {
    std::shared_ptr<std::uint64_t> asked = std::make_shared<std::uint64_t>(0);
    ByteSource Make(std::string bytes) const {
        ByteSource inner = Source(std::move(bytes));
        ByteSource out;
        out.size = inner.size;
        auto counter = asked;
        out.read = [inner, counter](std::uint64_t at, void* dst, std::size_t n) {
            *counter += n;
            return inner.read(at, dst, n);
        };
        return out;
    }
};

} // namespace

// A HashFS v2 archive with a salt (the u16 after the version) hashes its paths with it: lookups without it find nothing, so
// the archive is refused with the reason, not read as one with no truck. Salt 0 still opens.
RR_TEST(HashFs_V2SaltedArchiveIsRefusedWithAReason) {
    std::string bytes = rrtest::BuildHashFsV2(kFiles);
    std::string why;
    RR_CHECK(OpenHashFsArchive(Source(bytes), &why) != nullptr);
    rrtest::PatchLe(bytes, 6, 0x0102, 2);
    why.clear();
    RR_CHECK(OpenHashFsArchive(Source(bytes), &why) == nullptr);
    RR_CHECK(why.find("salt") != std::string::npos);
    RR_CHECK(why.find("258") != std::string::npos); // 0x0102
}

// A damaged v2 header must not make the reader allocate what it claims: table sizes and offsets are checked against the
// file first, so no byte of the refused table is read.
RR_TEST(HashFs_V2TableSizesBeyondTheFileAreRefusedBeforeReading) {
    const std::string good = rrtest::BuildHashFsV2(kFiles);
    struct Patch {
        std::size_t at;
        std::uint64_t value;
        int bytes;
        std::uint64_t maxRead; // the header reads (20 + 49 bytes) and what the checks before the refusal read
        const char* what;
    };
    const std::uint64_t kHeaders = 20 + 49;
    const std::uint64_t entryPacked = static_cast<unsigned char>(good[16]) | (static_cast<unsigned char>(good[17]) << 8);
    const Patch patches[] = {
        {16, 0x7FFFFFFFu, 4, kHeaders, "entry table packed size past the file"},
        {24, 0x7FFFFFFFu, 4, kHeaders + entryPacked, "metadata table packed size past the file"},
        {28, good.size() + 10, 8, kHeaders, "entry table offset past the file"},
        {36, good.size() - 5, 8, kHeaders + entryPacked, "metadata table offset leaves too little room"},
        {12, 0x1FFFFFu, 4, kHeaders, "entry count whose table dwarfs the packed bytes"},
        {20, 0x3FFFFFFFu, 4, kHeaders, "metadata count past the cap"},
    };
    for (const Patch& p : patches) {
        std::string bytes = good;
        rrtest::PatchLe(bytes, p.at, p.value, p.bytes);
        CountingSource counting;
        std::string why;
        RR_CHECK(OpenHashFsArchive(counting.Make(bytes), &why) == nullptr);
        if (why.empty()) std::printf("    no reason for: %s\n", p.what);
        RR_CHECK(!why.empty());
        RR_CHECK(*counting.asked <= p.maxRead);
        if (*counting.asked > p.maxRead) std::printf("    %s: %llu bytes read\n", p.what, static_cast<unsigned long long>(*counting.asked));
    }
}
