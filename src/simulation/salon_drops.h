#pragma once
// The game's own raindrops on a bus's passenger windows while the plugin's water there is off ([Visual] BusPassengerWindows,
// 2026-11-13).
//
// The plugin leaves out every one of the game's drop draws in the cabin while it draws its own water (GameDrops::Hide): one draw per
// pane of the vehicle's glass_panes in view, in an order of the game's that changes as panes leave the picture. With the salon's pane
// switched off (its GPU time saved: about 1 ms on the MAN Lion's Coach looking at it), the passenger windows would be left dry. Their
// draws are told apart by the textures they carry instead of by their place in the pass: the drop draw's vertex shader holds three
// 128 x 128 float textures of the pane's own, its drops' state (door_mask.h, session sw15). The read-back of each draw's constants says
// which pane it drew - a pane the salon was built from or not (IsSalonGamePane) - and the textures of that draw are noted with it
// (SalonDropTextures); at the next draws, one carrying a salon pane's texture keeps the game's drops.
//
// The user, 2026-11-13: "por padrão essa simulação deve vir desativada no vidro dos passageiros, o jogador que escolhe ativar ou não".

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "utils/vec.h"

namespace rr::sim {

// One of the game's rain panes a bus's salon (its passenger windows) is built from: its half size and its centre in cabin space.
struct SalonGamePane {
    Vec2 half;
    Vec3 origin;
};

// A drop draw's pane is one of those when it has the same size (5 mm, as the game's pane list matches places) and its centre lies within
// kSalonPaneReach of the place noted: a drop draw's pane is placed through the camera of its own frame, which lags a turning head by
// centimetres to decimetres. A salon's panes lie a metre and more apart, the door window's pane is never one of them (UpdateSalonPanes),
// and a pane of the same size on the other side lies two metres off.
inline constexpr double kSalonPaneSize = 0.005; // m
inline constexpr double kSalonPaneReach = 0.30; // m
inline bool IsSalonGamePane(const std::vector<SalonGamePane>& panes, Vec2 half, Vec3 origin) {
    for (const SalonGamePane& p : panes)
        if (std::fabs(p.half.x - half.x) < kSalonPaneSize && std::fabs(p.half.y - half.y) < kSalonPaneSize && Length(p.origin - origin) < kSalonPaneReach)
            return true;
    return false;
}

// The textures the game's drop draws carry (identity only, never dereferenced), each with what the latest reading of its draw said:
// salon glass or not. A reading older than the one held changes nothing. Should the game hand a texture to another pane (a pool of
// them), the next reading of that pane takes it over within a few frames - Note says so, for the log. Full: the entry read longest
// ago gives way.
class SalonDropTextures {
public:
    static constexpr std::size_t kMax = 64;
    enum class Change { None, NewSalon, NewOther, ToSalon, ToOther };

    Change Note(const void* tex, bool salon, std::uint64_t frame) {
        if (!tex) return Change::None;
        for (std::size_t i = 0; i < count_; ++i) {
            Entry& e = entries_[i];
            if (e.tex != tex) continue;
            if (frame < e.frame) return Change::None;
            e.frame = frame;
            if (e.salon == salon) return Change::None;
            e.salon = salon;
            salonCount_ += salon ? 1 : -1;
            return salon ? Change::ToSalon : Change::ToOther;
        }
        std::size_t into = count_;
        if (count_ == kMax) {
            into = 0;
            for (std::size_t i = 1; i < count_; ++i)
                if (entries_[i].frame < entries_[into].frame) into = i;
            if (entries_[into].salon) --salonCount_;
        } else {
            ++count_;
        }
        entries_[into] = Entry{tex, salon, frame};
        if (salon) ++salonCount_;
        return salon ? Change::NewSalon : Change::NewOther;
    }
    // A draw with this texture is salon glass by the latest reading.
    bool Keep(const void* tex) const {
        if (!tex || salonCount_ == 0) return false;
        for (std::size_t i = 0; i < count_; ++i)
            if (entries_[i].tex == tex) return entries_[i].salon;
        return false;
    }
    bool AnySalon() const { return salonCount_ > 0; }
    std::size_t SalonCount() const { return static_cast<std::size_t>(salonCount_); }
    std::size_t Count() const { return count_; }
    void Clear() {
        count_ = 0;
        salonCount_ = 0;
    }

private:
    struct Entry {
        const void* tex = nullptr;
        bool salon = false;
        std::uint64_t frame = 0;
    };
    std::array<Entry, kMax> entries_{};
    std::size_t count_ = 0;
    std::ptrdiff_t salonCount_ = 0;
};

} // namespace rr::sim
