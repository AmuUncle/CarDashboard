#pragma once
#include <algorithm>
#include <cmath>

namespace dial::halo {
// Shared camera for the mesh, retained motion frames and their touch map.
// Units are the Halo design's model coordinates, before installation roll.
struct Lens {
    static constexpr float f = 1050.f, rim = 218.f, scale = 1.05f;
    float yaw, pitch, cy, sy, cp, sp, k, ax, ay, az, ox, oy;

    void set(int tiltX, int tiltY) {
        constexpr float rad = .01745329252f;
        yaw = std::clamp(tiltX, -340, 340) * .1f;
        pitch = std::clamp(tiltY, -340, 340) * .1f;
        sy = sinf(yaw * rad);
        cy = cosf(yaw * rad);
        sp = sinf(pitch * rad);
        cp = cosf(pitch * rad);
        const float nz = cy * cp;
        const float fit = sqrtf(1 - (rim / f) * (rim / f) * (1 - nz * nz));
        const float pan = scale * rim * rim * nz / (f * fit);
        k = scale * fit;
        ox = -pan * sy;
        oy = -pan * cy * sp;
        ax = sy * cp / f;
        ay = sp / f;
        az = nz / f;
    }

    struct XY {
        float x, y;
    };
    // Flat-image coordinates include the perspective magnification at z.
    // Ease between the raised cap and the printed scale in the dark bevel.
    static float depth(float x, float y) {
        const float rr = x * x + y * y;
        const float cap = std::clamp((132.f * 132 - rr) / (132.f * 132 - 86.f * 86), 0.f, 1.f);
        // The battery text lives in the recessed lower gap between 0 and 240.
        const float gap =
            std::clamp((y - 104.f) / 65.f, 0.f, 1.f) * std::clamp((102.f - fabsf(x)) / 58.f, 0.f, 1.f);
        return 12.f * cap - 55.f * gap;
    }
    XY project(float u, float v) const {
        const float z = depth(u, v);
        const float q = (1.f - z / f) / scale;
        const float x = u * q, y = v * q;
        const float w = k / (1.f - ax * x - ay * y - az * z);
        return {ox + (cy * x - sy * z) * w, oy + (cp * y - sp * (sy * x + cy * z)) * w};
    }
    XY inverse(float a, float b) const {
        const float u = (a - ox) / k, v = (b - oy) / k;
        const float nz = cy * cp;
        const float w = nz / (nz + (sy * u + cy * sp * v) / f);
        const float x = u * w / cy, y = (v + sy * sp * u / cy) * w / cp;
        // Move along the ray from the z=0 intersection to the appropriate
        // depth. No sampling of the displayed framebuffer is involved.
        auto at = [&](float z) {
            const float q = scale / (1.f - z / f);
            return XY{(x + (sy * cp - x / f) * (z / nz)) * q, (y + (sp - y / f) * (z / nz)) * q};
        };
        const float px = x * scale, py = y * scale;
        if (py > 100.f && fabsf(px) < 132.f) {
            const auto cell = at(-55.f);
            if (cell.y >= 169.f && fabsf(cell.x) <= 44.f)
                return cell;
        }
        const float z = depth(px, py);
        if (z == 0)
            return {px, py};
        const auto p = at(z);
        return at(depth(p.x, p.y));
    }
};
} // namespace dial::halo
