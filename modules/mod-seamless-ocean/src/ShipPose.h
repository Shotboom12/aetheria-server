#pragma once

// Aetheria: where a captain's ship is, by their own client's word. The server hears of a steered ship only now and
// then, and at speed or in a turn its idea of her lags by yards: guns fired from that spot go off astern of the
// holes. No game types here, so it can be run outside the game.
#include <cmath>
#include <cstdint>

namespace ShipPose {

struct Pose {
    float x = 0.0f, y = 0.0f, facing = 0.0f; // where she was drawn, and where her bow pointed
    float vx = 0.0f, vy = 0.0f;              // yards a second over the water: ahead, astern or sliding
    float turn = 0.0f;                       // radians a second
    uint32_t at = 0;                         // ms, when the server heard it
};

// Where she is `ms` after the word came: carried on along a curve that keeps turning as she was.
inline Pose Ahead(Pose p, uint32_t ms) {
    float const t = (ms > 1500 ? 1500 : ms) * 0.001f;
    float const half = p.turn * t * 0.5f, c = std::cos(half), s = std::sin(half);
    p.x += (p.vx * c - p.vy * s) * t;
    p.y += (p.vx * s + p.vy * c) * t;
    p.facing += p.turn * t;
    return p;
}

// Only a word that is fresh and near where the server has her is believed.
inline bool Believable(Pose const& p, float x, float y, float facing, uint32_t age) {
    return age < 1000 && std::hypot(p.x - x, p.y - y) < 25.0f &&
        std::fabs(std::remainder(p.facing - facing, 6.2831853f)) < 1.2f &&
        std::hypot(p.vx, p.vy) < 45.0f && std::fabs(p.turn) < 2.0f;
}

} // namespace ShipPose
