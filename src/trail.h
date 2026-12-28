// Where the player walked, and farm routes made from that. No game or Windows dependencies.
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <cstdio>
#include <ostream>
#include "nav.h"

namespace nav
{
    // One corner of a walked line. "start" means no line leads here from the point before: a riftgate, a door or a loading screen.
    struct TrailPoint { Vec3 pos; int area = -1; std::string level; int64_t time = 0; bool start = false; };

    inline float FromSegment(const Vec3& p, const Vec3& a, const Vec3& b, float* along = nullptr)
    {
        const float dx = b.x - a.x, dz = b.z - a.z, n = dx * dx + dz * dz;
        const float t = n > 0 ? std::clamp(((p.x - a.x) * dx + (p.z - a.z) * dz) / n, 0.f, 1.f) : 0;
        if (along) *along = t;
        return std::hypot(p.x - a.x - dx * t, p.z - a.z - dz * t);
    }

    struct Trail
    {
        static constexpr float kStep = 1.5f, kJump = 40, kBend = .7f, kLongest = 40; // metres
        static constexpr size_t kMost = 12000;
        std::vector<TrailPoint> points; uint64_t version = 0;
        std::vector<Vec3> between; // walked since the last fixed corner, to check that the straight line still fits

        void Clear() { points.clear(); between.clear(); ++version; }
        void Add(int area, const std::string& level, const Vec3& pos, int64_t time)
        {
            if (!points.empty())
            {
                auto& last = points.back(); const float moved = FlatDistance(last.pos, pos);
                if (last.area == area && moved < kStep) return;
                if (last.area == area && moved <= kJump)
                {
                    ++version;
                    // Straight on: move the last corner instead of adding one.
                    if (!last.start && points.size() > 1)
                    {
                        const Vec3& from = points[points.size() - 2].pos;
                        between.push_back(last.pos);
                        if (FlatDistance(from, pos) <= kLongest && std::all_of(between.begin(), between.end(), [&](const Vec3& p) { return FromSegment(p, from, pos) < kBend; }))
                        { last = { pos, area, level, time, false }; return; }
                    }
                    between.clear(); points.push_back({ pos, area, level, time, false });
                    if (points.size() > kMost) { points.erase(points.begin(), points.begin() + kMost / 4); points.front().start = true; }
                    return;
                }
            }
            ++version; between.clear();
            // A start that never became a line is only a spot passed while loading.
            if (!points.empty() && points.back().start) points.pop_back();
            points.push_back({ pos, area, level, time, true });
        }
    };

    // The part of a line inside a picture of w by h; false when none of it is.
    inline bool Clip(float& ax, float& ay, float& bx, float& by, float w, float h)
    {
        const float dx = bx - ax, dy = by - ay; float from = 0, to = 1;
        for (const auto& [d, room] : { std::pair{ -dx, ax }, { dx, w - ax }, { -dy, ay }, { dy, h - ay } })
        {
            if (d == 0) { if (room < 0) return false; continue; }
            const float t = room / d;
            if (d < 0) from = std::max(from, t); else to = std::min(to, t);
        }
        if (from > to) return false;
        const float x = ax, y = ay; ax = x + dx * from; ay = y + dy * from; bx = x + dx * to; by = y + dy * to; return true;
    }
    struct Line { float ax, ay, bx, by; };
    // The part of a line inside a circle around 0,0.
    inline bool ClipRound(Line& l, float radius)
    {
        const float dx = l.bx - l.ax, dy = l.by - l.ay, a = dx * dx + dy * dy, b = l.ax * dx + l.ay * dy, c = l.ax * l.ax + l.ay * l.ay - radius * radius;
        if (a <= 0) return c <= 0;
        const float d = b * b - a * c; if (d <= 0) return false;
        const float root = std::sqrt(d), from = std::max(0.f, (-b - root) / a), to = std::min(1.f, (-b + root) / a);
        if (from >= to) return false;
        l = { l.ax + dx * from, l.ay + dy * from, l.ax + dx * to, l.ay + dy * to }; return true;
    }
    // The corners of a thin line, clockwise on a screen where y goes down: the game does not draw shapes the other way around.
    struct Corner { float x, y; };
    inline std::array<Corner, 4> Quad(const Line& l, float width)
    {
        const float dx = l.bx - l.ax, dy = l.by - l.ay, n = std::max(std::hypot(dx, dy), .001f), x = -dy / n * width / 2, y = dx / n * width / 2;
        return { Corner{ l.ax - x, l.ay - y }, { l.bx - x, l.by - y }, { l.bx + x, l.by + y }, { l.ax + x, l.ay + y } };
    }
    // What drawing needs of a trail point; copying these is much cheaper than copying the level names along.
    struct Spot { Vec3 pos; int area; bool start; };
    inline std::vector<Spot> Spots(const std::vector<TrailPoint>& points) { std::vector<Spot> out; out.reserve(points.size()); for (const auto& p : points) out.push_back({ p.pos, p.area, p.start }); return out; }
    // Lines within so many metres of a place, relative to it, for the minimap: x and z say how a metre that way looks on screen.
    inline std::vector<Line> Around(const std::vector<Spot>& points, int area, const Vec3& at, float metres, float radius, Corner x, Corner z)
    {
        std::vector<Line> out;
        for (size_t i = 1; i < points.size() && out.size() < 400; ++i)
        {
            const auto &a = points[i - 1], &b = points[i];
            if (b.start || a.area != area || b.area != area || FromSegment(at, a.pos, b.pos) > metres) continue;
            const float ax = a.pos.x - at.x, az = a.pos.z - at.z, bx = b.pos.x - at.x, bz = b.pos.z - at.z;
            Line l{ ax * x.x + az * z.x, ax * x.y + az * z.y, bx * x.x + bz * z.x, bx * x.y + bz * z.y };
            if (ClipRound(l, radius)) out.push_back(l);
        }
        return out;
    }
    // Lines to draw for the part of a trail in this area. Corners closer together on screen than "least" pixels are joined, and
    // when there are more than "most" lines the picture gets coarser instead of slower.
    template<class Project> std::vector<Line> Lines(const std::vector<Spot>& points, int area, float w, float h, float least, size_t most, Project project)
    {
        struct Dot { float x, y; bool start; };
        std::vector<Dot> dots; bool broken = true;
        for (const auto& p : points)
        {
            if (p.area != area) { broken = true; continue; }
            const auto [x, y] = project(p.pos);
            if (!std::isfinite(x) || !std::isfinite(y)) { broken = true; continue; }
            dots.push_back({ x, y, broken || p.start }); broken = false;
        }
        for (;; least *= 2)
        {
            std::vector<Line> out;
            for (size_t i = 1, from = 0; i < dots.size(); ++i)
            {
                if (dots[i].start) { from = i; continue; }
                const bool last = i + 1 == dots.size() || dots[i + 1].start;
                if (!last && std::hypot(dots[i].x - dots[from].x, dots[i].y - dots[from].y) < least) continue;
                Line l{ dots[from].x, dots[from].y, dots[i].x, dots[i].y }; from = i;
                if (Clip(l.ax, l.ay, l.bx, l.by, w, h)) out.push_back(l);
            }
            if (out.size() <= most || least > 64) { if (out.size() > most) out.resize(most); return out; }
        }
    }

    // Text form, shared with the app: P, x, y, z, 1 when a new line starts, unix time, level; separated by tabs.
    inline void Write(std::ostream& out, const std::vector<TrailPoint>& points)
    {
        char line[128];
        for (const auto& p : points)
        {
            std::snprintf(line, sizeof line, "P\t%.1f\t%.1f\t%.1f\t%d\t%lld\t", p.pos.x, p.pos.y, p.pos.z, int(p.start), static_cast<long long>(p.time));
            out << line << p.level << '\n';
        }
    }
}
