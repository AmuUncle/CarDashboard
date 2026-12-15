// Portable C++17. No browser, RTOS or LCD driver dependency.
#pragma once
#include <cstddef>
#include <cstdint>

namespace dial::halo {
inline constexpr int side = 466;
#if defined(ESP_PLATFORM) || defined(HALO_FAST_LIGHT)
// Two 9,320-byte depth strips fit in the separate internal heap regions
// remaining after tearing down a captive portal. Split the frame 12 + 12.
inline constexpr int strip = 20;
#else
inline constexpr int strip = 32;
#endif
struct Input {
    int speed = 88, soc = 72, km = 356;
    char gear = 'D';
    bool range = false, over = false, alert = false, footer = false;
    int tiltX = 0, tiltY = 0; // filtered MotionEffect pose in tenths of a degree, before auto-level
    int hueOffset = 0;
    uint32_t accent = 0x237eff;
    int level = 0; // Installation correction in tenths of a degree. Hit targets stay logical.
    // Optional round-panel crop. Each of the side rows gives the number of
    // unused pixels at either end. A null mask requests the full square.
    const uint8_t *insets = nullptr;
    bool energyArc = true;
    bool fixedTint = false;
    // Front-facing logical source for the motion compositor. speedOnly
    // promises the last retained destination with unchanged other readings.
    bool speedOnly = false;
    bool retained = false, prewarm = false;
#ifdef HALO_SCANLINE
    bool scanline = true;
#else
    bool scanline = false;
#endif
};
struct Result {
    int tapX = 0, tapY = 0; // projected battery target before installation rotation
    int triangles = 0, strips = 0;
    float yaw = 0, pitch = 0;
    explicit operator bool() const { return triangles != 0; }
};

// Optional strip backend dispatcher. Both bands (0 and 1) must have
// finished before returning. The callback takes no ownership of its arguments.
using DrawBand = void (*)(void *, unsigned);
using Dispatch = void (*)(DrawBand, void *);

// One renderer per drawing task. Allocate the internal mesh lazily, never on
// the stack. dst points to at least side rows; stride is measured in pixels.
class Renderer {
    struct State;
    State *state_ = nullptr;

  public:
    Renderer() = default;
    ~Renderer();
    // The owner may release all scratch between frames. The next draw recreates it.
    void reset();
    Renderer(const Renderer &) = delete;
    Renderer &operator=(const Renderer &) = delete;
    Result render(uint16_t *dst, int stride, const Input &input, Dispatch split = nullptr);
    // Offline bake support (strip-light build only). Copies the two
    // pre-rendered plates plus the per-row chord table. tools/halo_bake uses
    // this to emit C arrays for the firmware; it never runs on the device.
    bool exportPlates(uint16_t *cold, uint16_t *guide, int16_t *arc) const;
};
} // namespace dial::halo
