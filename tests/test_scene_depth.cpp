#include "test_framework.h"

#include <vector>

#include "graphics/scene_depth_choice.h"
#include "graphics/view_numbering.h"

using namespace rr::gfx;

namespace {

// A frame's depth buffers as the game binds them (frame capture, vanilla 1.61): shadow maps without a color target, mirrors
// drawn forward into 1024x1024, the reflection probe (six cube faces, then a G-buffer) at 512x512, a deferred 512x1024 view,
// and the main view's G-buffer last. The auxiliary views keep their size at any output; the main view follows the output.
std::vector<DepthCandidate> DeferredFrame(unsigned mainW, unsigned mainH, unsigned mainDraws) {
    return {
        {4096, 4096, 1, 900, false, false, false}, // sun shadow map (depth only)
        {1024, 1024, 1, 400, true, false, false},  // mirrors
        {512, 512, 1, 1671, true, false, false},   // reflection probe: its draws in the 1080p log of 2026-11-03 16:38
        {512, 1024, 1, 300, true, false, false},
        {mainW, mainH, 1, mainDraws, true, true, false},
    };
}

} // namespace

RR_TEST(SceneDepth_MainViewIsTheLastDeferredViewAt1080p) {
    // At a 1080p output the 512x512 probe passes the size test (a quarter of the output), and with the main view looking at
    // an empty field it had more draws: before, it took the scene depth and kept it.
    auto frame = DeferredFrame(1920, 1080, 900);
    RR_CHECK_EQ(ChooseSceneDepth(frame, 1920, 1080, 4), 4);
    frame[2].current = true; // the probe held the choice: the main view takes it back at once
    RR_CHECK_EQ(ChooseSceneDepth(frame, 1920, 1080, 4), 4);
    // Render scale 25 %: the main view is smaller than the probe.
    RR_CHECK_EQ(ChooseSceneDepth(DeferredFrame(480, 270, 600), 1920, 1080, 4), 4);
    // snowymoon at 75 %: 1440x1080 into a 1920x1080 back buffer (measured), not the output's aspect.
    RR_CHECK_EQ(ChooseSceneDepth(DeferredFrame(1440, 1080, 1938), 1920, 1080, 4), 4);
}

RR_TEST(SceneDepth_NoneWhileTheBackBufferIsRecreated) {
    // ResizeBuffers: the back buffer's size is unknown until the next frame acquires it, so no size test can be made.
    RR_CHECK_EQ(ChooseSceneDepth(DeferredFrame(1920, 1080, 1861), 0, 0, 4), -1);
}

RR_TEST(SceneDepth_WithoutGbufferTheMostDrawsWithAClearMajority) {
    std::vector<DepthCandidate> frame = {
        {1920, 1080, 1, 1000, true, false, true}, // the current choice
        {1920, 1080, 1, 1400, true, false, false},
        {256, 256, 1, 5000, true, false, false},  // under a quarter of the output: never
    };
    RR_CHECK_EQ(ChooseSceneDepth(frame, 1920, 1080, 4), 0);
    frame[1].draws = 1500;
    RR_CHECK_EQ(ChooseSceneDepth(frame, 1920, 1080, 4), 1);
    // A current choice that fails the size test is not kept by its draws (after a resize to a larger output).
    frame[0] = {512, 512, 1, 1600, true, false, true};
    frame[1].draws = 1000;
    RR_CHECK_EQ(ChooseSceneDepth(frame, 2560, 1440, 4), 1);
}

RR_TEST(SceneDepth_FallsBackToDrawsWhenTheLastGbufferFailsTheTests) {
    // A multisampled main view cannot be read as the scene depth: the most drawn single-sample one, as before.
    auto frame = DeferredFrame(1920, 1080, 2000);
    frame[4].samples = 4;
    RR_CHECK_EQ(ChooseSceneDepth(frame, 1920, 1080, 4), 2);
    frame[4].samples = 1;
    frame[4].withColor = false;
    RR_CHECK_EQ(ChooseSceneDepth(frame, 1920, 1080, 4), 2);
    frame[4].withColor = true;
    frame[4].draws = 0;
    RR_CHECK_EQ(ChooseSceneDepth(frame, 1920, 1080, 4), 2);
}

RR_TEST(SceneDepth_SeveralViewsTheMainOnesDepth) {
    // A player's picture of several views side by side (7680x1440, the game's multi-monitor mode): each view on a depth of its
    // own size, the last drawn not the main one. The main view's depth is taken; without it known, the last deferred view as
    // before.
    std::vector<DepthCandidate> frame = {
        {2558, 1440, 1, 1200, true, false, false}, // the middle view
        {1928, 1440, 1, 800, true, false, false},
        {1920, 1440, 1, 900, true, true, false},   // drawn last
    };
    RR_CHECK_EQ(ChooseSceneDepth(frame, 7680, 1440, 4), 2);
    frame[0].mainView = true;
    RR_CHECK_EQ(ChooseSceneDepth(frame, 7680, 1440, 4), 0);
    // A main view's depth that fails the tests (multisampled) is not taken for it.
    frame[0].samples = 4;
    RR_CHECK_EQ(ChooseSceneDepth(frame, 7680, 1440, 4), 2);
}

namespace {

// A frame of the game's multi-monitor mode 4 on a Scania Touring with the mirrors drawn as deferred views (frame capture of
// session s206, ETS2 1.62.3.3): two views on each of the three mirror depths, then the left, the right and the middle view on
// one depth of their own; only those three reach the back buffer. Returns the tags of the picture's three views.
struct TouringFrame {
    int left = -1, right = -1, middle = -1;
};
TouringFrame DrawTouringFrame(ViewNumbering& n, const void* viewsDepth) {
    static const int mirrorA = 0, mirrorB = 0, mirrorC = 0;
    for (const void* d : {static_cast<const void*>(&mirrorA), static_cast<const void*>(&mirrorB), static_cast<const void*>(&mirrorC)}) {
        (void)n.Start(d);
        (void)n.Start(d);
    }
    TouringFrame f;
    f.left = n.Start(viewsDepth);
    f.right = n.Start(viewsDepth);
    f.middle = n.Start(viewsDepth);
    for (int tag : {f.middle, f.left, f.right}) n.Reached(tag);
    n.EndFrame();
    return f;
}

} // namespace

RR_TEST(ViewNumbering_MirrorsDrawnAsViewsTakeNoNumber) {
    ViewNumbering n;
    const int viewsDepth = 0;
    // The first frame knows no depth yet: the views are numbered in the frame's order, as before - the six mirrors first, and
    // the middle view, the ninth, gets no number. It is followed all the same, and its picture reaches the back buffer.
    TouringFrame f = DrawTouringFrame(n, &viewsDepth);
    RR_CHECK_EQ(f.left, 6);
    RR_CHECK_EQ(f.right, 7);
    RR_CHECK(!ViewNumbering::Numbered(f.middle) && f.middle >= ViewNumbering::kMaxViews);
    RR_CHECK_EQ(n.ScreenDepths(), 1);
    RR_CHECK(n.OfThePicture(&viewsDepth));
    // From the next frame on only the picture's views take numbers: 0, 1 and 2, whatever the mirrors do.
    for (int frame = 0; frame < 3; ++frame) {
        f = DrawTouringFrame(n, &viewsDepth);
        RR_CHECK_EQ(f.left, 0);
        RR_CHECK_EQ(f.right, 1);
        RR_CHECK_EQ(f.middle, 2);
        RR_CHECK_EQ(n.LastNumbered(), 3);
        RR_CHECK_EQ(n.LastOthers(), 6);
        RR_CHECK_EQ(n.LastUnfollowed(), 0);
    }
}

RR_TEST(ViewNumbering_PlainFramesAsBefore) {
    // Three views and no deferred mirror (DAF XF, session s168e), two eyes in VR (s178d), a single view: numbered in order.
    ViewNumbering n;
    const int depth = 0;
    for (int frame = 0; frame < 3; ++frame) {
        RR_CHECK_EQ(n.Start(&depth), 0);
        RR_CHECK_EQ(n.Start(&depth), 1);
        RR_CHECK_EQ(n.Start(&depth), 2);
        n.Reached(2), n.Reached(0), n.Reached(1);
        n.EndFrame();
        RR_CHECK_EQ(n.LastOthers(), 0);
    }
    // Views on depths of their own sizes (a player's 7680x1440 picture): each depth is the picture's.
    ViewNumbering own;
    const int a = 0, b = 0, c = 0;
    for (int frame = 0; frame < 2; ++frame) {
        RR_CHECK_EQ(own.Start(&a), 0);
        RR_CHECK_EQ(own.Start(&b), 1);
        RR_CHECK_EQ(own.Start(&c), 2);
        own.Reached(0), own.Reached(1), own.Reached(2);
        own.EndFrame();
    }
    RR_CHECK_EQ(own.ScreenDepths(), 3);
}

RR_TEST(ViewNumbering_ANewDepthIsLearntAndALoadingScreenChangesNothing) {
    ViewNumbering n;
    const int before = 0, after = 0, mirror = 0;
    RR_CHECK_EQ(n.Start(&before), 0);
    n.Reached(0);
    n.EndFrame();
    // A frame with no view in the back buffer (a loading screen): the depth known stays.
    n.EndFrame();
    RR_CHECK(n.OfThePicture(&before));
    // Another render size: the view's new depth is not the picture's yet - followed without a number for one frame, then numbered.
    (void)n.Start(&mirror);
    const int tag = n.Start(&after);
    RR_CHECK(!ViewNumbering::Numbered(tag) && tag >= ViewNumbering::kMaxViews);
    n.Reached(tag);
    n.EndFrame();
    RR_CHECK(n.OfThePicture(&after));
    RR_CHECK(n.OfThePicture(&before)); // (kept for a while: see the depths drawn on in turn, below)
    RR_CHECK(!n.OfThePicture(&mirror));
    RR_CHECK(!ViewNumbering::Numbered(n.Start(&mirror)));
    RR_CHECK_EQ(n.Start(&after), 0);
    n.EndFrame();
    // The depth of before is forgotten once no view on it has reached the back buffer for kKeepFrames frames.
    for (int frame = 0; frame <= ViewNumbering::kKeepFrames; ++frame) {
        RR_CHECK_EQ(n.Start(&after), 0);
        n.Reached(0);
        n.EndFrame();
    }
    RR_CHECK(n.OfThePicture(&after));
    RR_CHECK(!n.OfThePicture(&before));
    // More views in a frame than are followed: told, and never past the tables.
    ViewNumbering many;
    many.Start(&before), many.Reached(0), many.EndFrame();
    for (int i = 0; i < ViewNumbering::kMaxOthers + 5; ++i) (void)many.Start(&mirror);
    RR_CHECK_EQ(many.Start(&mirror), -1);
    many.Reached(-1);
    many.Reached(ViewNumbering::kMaxViews + ViewNumbering::kMaxOthers + 3);
    many.EndFrame();
    RR_CHECK_EQ(many.LastOthers(), ViewNumbering::kMaxOthers);
    RR_CHECK_EQ(many.LastUnfollowed(), 6);
    RR_CHECK(many.OfThePicture(&before));
}

RR_TEST(ViewNumbering_DepthsDrawnOnInTurnAreBothThePictures) {
    // A view drawn on one depth in a frame and on another in the next (two depths in turn): with only the last frame's depths
    // kept, each was "not known yet" in its frame and the view took a number in the first frame alone.
    ViewNumbering n;
    const int even = 0, odd = 0, mirror = 0;
    int numberedFrames = 0;
    for (int frame = 0; frame < 12; ++frame) {
        (void)n.Start(&mirror);
        const int tag = n.Start(frame % 2 ? &odd : &even);
        n.Reached(tag);
        n.EndFrame();
        if (frame >= 2) {
            RR_CHECK(ViewNumbering::Numbered(tag));
            RR_CHECK_EQ(tag, 0);
        }
        numberedFrames += ViewNumbering::Numbered(tag) ? 1 : 0;
    }
    RR_CHECK(numberedFrames >= 10);
    RR_CHECK(n.OfThePicture(&even) && n.OfThePicture(&odd) && !n.OfThePicture(&mirror));
    // More depths than are kept: the one unseen the longest goes, never past the table.
    ViewNumbering wide;
    static const int depths[ViewNumbering::kMaxScreenDepths + 3] = {};
    for (int d = 0; d < ViewNumbering::kMaxScreenDepths + 3; ++d) {
        const int tag = wide.Start(&depths[d]);
        wide.Reached(tag);
        wide.EndFrame();
    }
    RR_CHECK_EQ(wide.ScreenDepths(), ViewNumbering::kMaxScreenDepths);
    RR_CHECK(wide.OfThePicture(&depths[ViewNumbering::kMaxScreenDepths + 2]));
    RR_CHECK(!wide.OfThePicture(&depths[0]));
}

RR_TEST(SceneDepth_TheRaindropDrawsDepthAgreesAdoptsOrWaits) {
    // (robustness item 3: ResolveDropAnchor - the scene depth told by the game's own raindrop draw)
    const int k = 5;
    DropAnchorInput in;
    // No raindrop pass this frame: nothing to do (the structural rule alone).
    RR_CHECK(ResolveDropAnchor(in, k) == DropAnchorAction::None);
    // The anchor is the depth in use: confirmed.
    in = {true, 1, true, true, true};
    RR_CHECK(ResolveDropAnchor(in, k) == DropAnchorAction::Agree);
    in = {true, 1, true, false, true}; // (not yet published: confirmed too - the caller publishes it at once)
    RR_CHECK(ResolveDropAnchor(in, k) == DropAnchorAction::Agree);
    // No usable depth (none found, or the structural rule settling): taken at once.
    in = {true, 1, false, false, false};
    RR_CHECK(ResolveDropAnchor(in, k) == DropAnchorAction::Adopt);
    // A usable depth that was not bound this frame (recreated by a resize, or a frame without that pass): taken at once.
    in = {true, 1, false, true, false};
    RR_CHECK(ResolveDropAnchor(in, k) == DropAnchorAction::Adopt);
    // Another usable depth bound this frame: the anchor must hold k frames first (a mirror's pass in one frame moves nothing).
    for (int s = 1; s < k; ++s) {
        in = {true, s, false, true, true};
        RR_CHECK(ResolveDropAnchor(in, k) == DropAnchorAction::Wait);
    }
    in = {true, k, false, true, true};
    RR_CHECK(ResolveDropAnchor(in, k) == DropAnchorAction::Adopt);
    in = {true, k + 40, false, true, true};
    RR_CHECK(ResolveDropAnchor(in, k) == DropAnchorAction::Adopt);
}
