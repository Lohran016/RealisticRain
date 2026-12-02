#pragma once
// Which of a frame's deferred views take a number (FrameTracker::ViewLayout), without D3D: unit tested.
//
// A deferred view starts at a G-buffer pass on a view-sized depth cleared since the last one. The picture's own views - one,
// or several side by side in the game's multi-monitor modes and in VR - are not the only ones: with its mirrors at a high
// quality the game draws each mirror as a deferred view too, before them (ETS2 1.62.3.3, Scania Touring, session s206: six
// mirror views on 1024x512, 512x512 and 512x1024 depths, then the three 640x1080 views of mode 4 on one depth of their own).
// Numbered in the frame's order, the mirrors took six of the eight numbers and the picture's third view - the middle one,
// drawn last - got none: the plugin saw two views, then a single one, and drew the water over the whole picture with one
// view's glass (sessions s202 to s205).
//
// The picture's views are told by where their picture ends: in the back buffer. The depths of the views that reached it in a
// frame are kept, and from the next frame on only the views on those depths take numbers. The others are followed without a
// number (a tag past the numbers), so that a view of the picture on a depth not known yet - the first frame, another render
// size - is learnt as soon as its picture reaches the back buffer; a frame in which none does (a loading screen) changes
// nothing. The caller must follow the views without a number to the back buffer as it does the numbered ones
// (FrameTracker::FollowViewPicture runs while any view is tagged): with only numbered views followed, a frame in which no
// view took a number - every depth made anew - learnt nothing, and no view took a number again (found by review).

#include <array>

namespace rr::gfx {

class ViewNumbering {
public:
    static constexpr int kMaxViews = 8;        // numbered views a frame: the numbers the tracker's events carry
    static constexpr int kMaxOthers = 24;      // views followed without a number a frame
    static constexpr int kMaxScreenDepths = 8; // depths of the picture's views (mode 4's share one; a player's three had one each)
    static constexpr int kKeepFrames = 120;    // frames a depth stays the picture's after its last view reached the back buffer

    // A view starts on this depth (identity only). Its tag: 0 .. kMaxViews-1 a numbered view, kMaxViews and up a view followed
    // without a number, -1 a view not followed (more views in the frame than are followed).
    int Start(const void* depth) {
        if ((screenCount_ == 0 || OfThePicture(depth)) && numbered_ < kMaxViews) {
            numberedDepth_[static_cast<size_t>(numbered_)] = depth;
            numberedReached_[static_cast<size_t>(numbered_)] = false;
            return numbered_++;
        }
        if (others_ < kMaxOthers) {
            otherDepth_[static_cast<size_t>(others_)] = depth;
            otherReached_[static_cast<size_t>(others_)] = false;
            return kMaxViews + others_++;
        }
        ++unfollowed_;
        return -1;
    }
    static bool Numbered(int tag) { return tag >= 0 && tag < kMaxViews; }

    // The picture of the view of this tag reached the back buffer.
    void Reached(int tag) {
        if (Numbered(tag)) {
            if (tag < numbered_) numberedReached_[static_cast<size_t>(tag)] = true;
        } else if (tag >= kMaxViews && tag - kMaxViews < others_) {
            otherReached_[static_cast<size_t>(tag - kMaxViews)] = true;
        }
    }

    // The end of the frame: the depths of the views that reached the back buffer are the picture's from now on. A depth stays
    // the picture's for kKeepFrames frames after its last view reached the back buffer (frames in which some view did: a
    // loading screen changes nothing) - a game that draws its views on two depths in turn, a frame each, would otherwise
    // have each of them learnt a frame late for good; then it is forgotten (a depth made anew for another render size).
    void EndFrame() {
        bool any = false;
        for (int v = 0; v < numbered_; ++v) any = any || numberedReached_[static_cast<size_t>(v)];
        for (int o = 0; o < others_; ++o) any = any || otherReached_[static_cast<size_t>(o)];
        if (any) {
            for (int i = 0; i < screenCount_; ++i) ++screenAge_[static_cast<size_t>(i)];
            auto seen = [&](const void* d) {
                if (!d) return;
                for (int i = 0; i < screenCount_; ++i)
                    if (screen_[static_cast<size_t>(i)] == d) {
                        screenAge_[static_cast<size_t>(i)] = 0;
                        return;
                    }
                int at = screenCount_;
                if (at >= kMaxScreenDepths) { // (full: the one unseen the longest goes)
                    at = 0;
                    for (int i = 1; i < screenCount_; ++i)
                        if (screenAge_[static_cast<size_t>(i)] > screenAge_[static_cast<size_t>(at)]) at = i;
                } else {
                    ++screenCount_;
                }
                screen_[static_cast<size_t>(at)] = d;
                screenAge_[static_cast<size_t>(at)] = 0;
            };
            for (int v = 0; v < numbered_; ++v)
                if (numberedReached_[static_cast<size_t>(v)]) seen(numberedDepth_[static_cast<size_t>(v)]);
            for (int o = 0; o < others_; ++o)
                if (otherReached_[static_cast<size_t>(o)]) seen(otherDepth_[static_cast<size_t>(o)]);
            int kept = 0;
            for (int i = 0; i < screenCount_; ++i) {
                if (screenAge_[static_cast<size_t>(i)] > kKeepFrames) continue;
                screen_[static_cast<size_t>(kept)] = screen_[static_cast<size_t>(i)];
                screenAge_[static_cast<size_t>(kept)] = screenAge_[static_cast<size_t>(i)];
                ++kept;
            }
            screenCount_ = kept;
        }
        lastNumbered_ = numbered_;
        lastOthers_ = others_;
        lastUnfollowed_ = unfollowed_;
        numbered_ = others_ = unfollowed_ = 0;
    }

    // The device or its targets went: the identities mean nothing any more.
    void Forget() { *this = ViewNumbering{}; }

    bool OfThePicture(const void* depth) const {
        for (int i = 0; i < screenCount_; ++i)
            if (screen_[static_cast<size_t>(i)] == depth) return true;
        return false;
    }
    int ScreenDepths() const { return screenCount_; }
    // The frame before: views numbered, views followed without a number (mirrors, a view on a depth not known yet) and views
    // not followed at all.
    int LastNumbered() const { return lastNumbered_; }
    int LastOthers() const { return lastOthers_; }
    int LastUnfollowed() const { return lastUnfollowed_; }

private:
    std::array<const void*, kMaxViews> numberedDepth_{};
    std::array<bool, kMaxViews> numberedReached_{};
    std::array<const void*, kMaxOthers> otherDepth_{};
    std::array<bool, kMaxOthers> otherReached_{};
    std::array<const void*, kMaxScreenDepths> screen_{};
    std::array<int, kMaxScreenDepths> screenAge_{}; // frames since a view on it last reached the back buffer
    int numbered_ = 0, others_ = 0, unfollowed_ = 0, screenCount_ = 0;
    int lastNumbered_ = 0, lastOthers_ = 0, lastUnfollowed_ = 0;
};

} // namespace rr::gfx
