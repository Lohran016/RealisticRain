#include "test_framework.h"

#include "config/ini.h"

using namespace rr;

RR_TEST(Ini_ParsesSectionsKeysAndComments) {
    const char* text =
        "; leading comment\n"
        "[General]\n"
        "Enabled=true\n"
        "MenuHotkey = ALT+R   ; trailing comment\n"
        "\n"
        "# hash comment\n"
        "[Rain]\r\n"
        "Intensity=0.65\r\n"
        "TrailLifetime = 12.0\r\n";
    std::vector<std::string> warnings;
    auto doc = IniDocument::Parse(text, &warnings);
    RR_CHECK(warnings.empty());
    RR_CHECK(doc.Find("general", "enabled") != nullptr);
    RR_CHECK_EQ(*doc.Find("General", "MenuHotkey"), std::string("ALT+R"));
    RR_CHECK_EQ(*doc.Find("RAIN", "intensity"), std::string("0.65"));
    RR_CHECK_EQ(*doc.Find("Rain", "TrailLifetime"), std::string("12.0"));
    RR_CHECK(doc.Find("Rain", "Missing") == nullptr);
    RR_CHECK(doc.Find("Missing", "Intensity") == nullptr);
}

RR_TEST(Ini_ReopenedSectionAndDuplicates) {
    std::vector<std::string> warnings;
    auto doc = IniDocument::Parse("[A]\nx=1\n[B]\ny=2\n[A]\nz=3\nx=4\n", &warnings);
    RR_CHECK_EQ(*doc.Find("A", "x"), std::string("4"));
    RR_CHECK_EQ(*doc.Find("A", "z"), std::string("3"));
    RR_CHECK_EQ(*doc.Find("B", "y"), std::string("2"));
    RR_CHECK_EQ(warnings.size(), size_t{1});
}

RR_TEST(Ini_MalformedLinesProduceWarningsNotFailure) {
    std::vector<std::string> warnings;
    auto doc = IniDocument::Parse("[Ok]\nnot a pair\n[Broken\nk=v\n", &warnings);
    RR_CHECK_EQ(warnings.size(), size_t{2});
    RR_CHECK_EQ(*doc.Find("Ok", "k"), std::string("v"));
}

RR_TEST(Ini_Utf8BomAndQuotes) {
    auto doc = IniDocument::Parse("\xEF\xBB\xBF[S]\nName=\"hello world\"\n");
    RR_CHECK_EQ(*doc.Find("S", "Name"), std::string("hello world"));
}

RR_TEST(Ini_ValueParsers) {
    RR_CHECK_EQ(ParseBoolValue("TRUE").value(), true);
    RR_CHECK_EQ(ParseBoolValue(" off ").value(), false);
    RR_CHECK(!ParseBoolValue("maybe").has_value());
    RR_CHECK_NEAR(ParseDoubleValue("0.75").value(), 0.75, 1e-12);
    RR_CHECK_NEAR(ParseDoubleValue("0,75").value(), 0.75, 1e-12); // pt-BR decimal comma
    RR_CHECK_NEAR(ParseDoubleValue("+12").value(), 12.0, 1e-12);
    RR_CHECK_NEAR(ParseDoubleValue("-3.5e-2").value(), -0.035, 1e-12);
    RR_CHECK(!ParseDoubleValue("1,000,000").has_value());
    RR_CHECK(!ParseDoubleValue("abc").has_value());
    RR_CHECK(!ParseDoubleValue("1.0x").has_value());
    RR_CHECK(!ParseDoubleValue("nan").has_value());
    RR_CHECK_EQ(ParseIntValue("1337").value(), 1337LL);
    RR_CHECK(!ParseIntValue("13.5").has_value());
}

RR_TEST(Ini_SerializeRoundTrip) {
    IniDocument doc;
    doc.Set("General", "Enabled", "true");
    doc.Set("Rain", "Intensity", FormatFloatValue(0.65));
    doc.Set("General", "MenuHotkey", "ALT+R");
    auto again = IniDocument::Parse(doc.Serialize());
    RR_CHECK_EQ(*again.Find("General", "Enabled"), std::string("true"));
    RR_CHECK_EQ(*again.Find("General", "MenuHotkey"), std::string("ALT+R"));
    RR_CHECK_EQ(*again.Find("Rain", "Intensity"), std::string("0.65"));
}

RR_TEST(Ini_FormatFloat) {
    RR_CHECK_EQ(FormatFloatValue(1.0), std::string("1"));
    RR_CHECK_EQ(FormatFloatValue(0.1250), std::string("0.125"));
    RR_CHECK_EQ(FormatFloatValue(-0.00001), std::string("0"));
    RR_CHECK_EQ(FormatFloatValue(12.3456789, 2), std::string("12.35"));
}
