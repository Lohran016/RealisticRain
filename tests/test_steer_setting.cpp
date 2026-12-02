#include "test_framework.h"

#include "game/steer_setting.h"

using namespace rr::game;

RR_TEST(SteerSetting_ParsesTheProfilesCvars) {
    const char* cfg = "uset r_steering_wheel \"1\"\n"
                      "uset g_cam_steering_reverse \"1\"\n"
                      "uset g_cam_steering_value \"1.0\"\n"
                      "uset g_cam_steering \"0\"\n";
    SteerSetting s = ParseSteerConfig(cfg);
    RR_CHECK(s.known);
    RR_CHECK(!s.on);
    RR_CHECK_NEAR(s.value, 1.0, 1e-9);
    RR_CHECK(s.reverse);
    s = ParseSteerConfig("uset g_cam_steering_value \"0.5\"\r\nuset g_cam_steering \"1\"\r\nuset g_cam_steering_reverse \"0\"\r\n");
    RR_CHECK(s.known && s.on && !s.reverse);
    RR_CHECK_NEAR(s.value, 0.5, 1e-9);
    // absent: not known (the game's default is left to the learning)
    s = ParseSteerConfig("uset r_steering_wheel \"1\"\n");
    RR_CHECK(!s.known);
}

RR_TEST(SteerSetting_ProfileFolderIsTheNamesHex) {
    RR_CHECK(ProfileFolderName("RainTest") == "5261696E54657374");
    RR_CHECK(ProfileFolderName("Jos\xc3\xa9") == "4A6F73C3A9");
}
