#pragma once
// A side window's glass position, read from what the composite sees of the pane: per band of the pane's height, how many
// sampled pixels show this pane's glass, how many an opening (no glass, the outside world right behind) and how many the
// frame (no glass, something opaque within a few centimetres of the pane's plane: the door's frame and trim around the
// glass). A lowered window is glass from the door's seal up to its top edge and open above it; a closed one is glass up to
// the frame. Two things must not decide the reading: a strip of glass at the top of the frame that stays when the window goes
// down (a wind deflector, glazed trim), and the outside mirror, an opening below the edge once the glass has left it.

#include <array>
#include <cstdint>
#include <optional>
#include <string>

namespace rr::sim {

inline constexpr int kWindowBands = 32;

// How far a door window's pane reaches beyond its glass on every side (m; RainSystem::Impl::ApplySideCalibration): the closed
// glass's top edge lies this far below the pane's top when the pane was measured on the closed glass.
inline constexpr double kPaneMargin = 0.03;

struct WindowProfile {
    std::array<std::uint32_t, kWindowBands> glass{}; // band 0 at the pane's bottom (the door's seal)
    std::array<std::uint32_t, kWindowBands> open{};
    std::array<std::uint32_t, kWindowBands> frame{};
};

// What one profile tells about the glass's top edge, in m above the pane's bottom.
enum class WindowEdgeKind { None, Edge, Closed, Down };
struct WindowEdge {
    WindowEdgeKind kind = WindowEdgeKind::None;
    // Edge: the glass's top edge, an opening above it. Closed: the glass's top edge where it meets the frame (frame true), or
    // the top of the highest glass seen when the glass runs up to the pane's top (frame false: the closed glass may go on above
    // the pane). Down: the bottom of the lowest band seen - the glass's top edge is there or lower.
    double top = 0.0;
    bool frame = false;
};

// The edge in one profile (nothing when the picture does not show it: the top of the pane out of view, too few samples, glass
// left low down with nothing open above it).
WindowEdge WindowGlassEdge(const WindowProfile& profile, double paneHeight);

// Height of the glass's top edge above the pane's bottom (m): the pane's height when the window is closed, 0 when it is
// all the way down. Nothing when the picture does not show the edge (the top of the pane out of view, too few samples).
std::optional<double> WindowGlassTop(const WindowProfile& profile, double paneHeight);

// One character per band, bottom to top: 'G' glass, 'o' open, 'f' frame, '.' too few samples (diagnostics).
std::string WindowProfileText(const WindowProfile& profile);

// What the composite would count in a door window (tests, rain_lab): glass from the seal up to `glassTop`, open from there up to
// `closedTop` (the closed glass's top edge, where the frame begins), frame above it; m above the pane's bottom. Only bands
// [from, to] are in view, each with `perBand` samples.
WindowProfile SyntheticWindowProfile(double paneHeight, double glassTop, double closedTop, int from = 0, int to = kWindowBands - 1,
                                     std::uint32_t perBand = 120);

// ---- The glass of a door window, cell by cell -------------------------------------------------------------------------------------
// The profile above gives one height: the glass's top edge, taken as a straight line across the pane. Rain was let onto the glass
// below that line only. A lowered window is not always a rectangle under a line: its top edge is curved or slanted, a corner is
// rounded, and on the Scania 113H (a mod; session 142, 2026-11-09, the user's report) a strip of glass stays up along the front of the
// opening and bends into the part left above the sill - glass the game draws, above the line, that took no rain any more. So the
// composite also counts, per cell of the pane, the sampled pixels that show this pane's glass and those that show none (an opening
// or the frame); the map keeps those counts over the frames and says where glass is.

inline constexpr int kWindowMapU = 32;           // cells across the pane, from its left edge
inline constexpr int kWindowMapV = kWindowBands; // cells up the pane, from its bottom (the profile's bands)

// One frame's counts; cell (u, v) at index v * kWindowMapU + u.
struct WindowCells {
    std::array<std::uint32_t, kWindowMapU * kWindowMapV> glass{};
    std::array<std::uint32_t, kWindowMapU * kWindowMapV> other{};
};

// What the composite writes for a door window, in this order (shaders/composite.hlsl: g_window).
struct WindowReadback {
    WindowProfile profile;
    WindowCells cells;
};

class WindowGlassMap {
  public:
    // One frame's counts added to what is kept: a cell's kept counts fade by `kFade` each time it is seen, so a cell follows a change
    // of the glass within about ten frames it is seen in; a cell not seen keeps what it had.
    void Add(const WindowCells& cells);
    // The glass moved: what was learnt is of where it stood.
    void Forget();
    // Is there glass at (fu, fv) - fractions of the pane's width from its left edge and of its height from its bottom? `unknown`:
    // the answer where the map has not seen enough (or the point lies off the pane).
    bool Glass(double fu, double fv, bool unknown) const;
    // A cell's share of glass among its kept samples, or -1 when not known.
    double Share(int u, int v) const;
    int KnownCells() const;
    int GlassCells() const;
    // Glass cells whose centre lies above `fv` (a fraction of the pane's height): glass above a straight cut there.
    int GlassCellsAbove(double fv) const;
    // The top of the glass in column u, as a fraction of the pane's height (the highest cell with glass, and how much of it is
    // glass); false when the column's upper cells are not known or it holds no glass.
    bool ColumnTop(int u, double& fv) const;
    // The closed glass's top edge as a shape: per column, how far its top lies above (+) or below the median of the columns'
    // tops, in fractions of the pane's height, smoothed over three columns; a column that cannot tell takes its neighbours'.
    // False (all zero) unless three quarters of the columns can tell. Read while the window is closed: lowered, the pane is that
    // glass moved down - its top edge keeps this shape - and whatever else the game draws as glass in the opening is not the pane
    // (a rim left along the frame: the Scania 113H's glass, session 142b, drew a thin strip up the front of the opening and
    // along its top, and drops showed on it).
    bool TopShape(std::array<float, kWindowMapU>& shape) const;

    static constexpr float kFade = 0.85f;
    // Kept samples a cell needs to be known: with fewer, a few samples on the wrong side of an edge would decide it. A cell seen
    // with two samples a frame keeps about 13; a window small in the picture stays unknown (the straight cut then).
    static constexpr float kMinSamples = 12.0f;
    // Glass from this share on: a strip narrower than a cell (the Scania 113H's front strip is 3-4 cm, a cell 3 cm) shares its cells
    // with the opening beside it.
    static constexpr float kGlassShare = 0.35f;

  private:
    std::array<float, kWindowMapU * kWindowMapV> glass_{}, seen_{};
};

} // namespace rr::sim
