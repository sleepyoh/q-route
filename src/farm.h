// Farm routes: recorded walks to follow again. No game or Windows dependencies.
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <istream>
#include "trail.h"

namespace nav
{
    // A route file is the trail's text form with a few lines before it: QAROUTE 1, and N with the name. Other lines are the app's.
    struct Route
    {
        std::string name;
        std::vector<TrailPoint> points;
        std::vector<float> metres; // walked up to each point; the way across a riftgate or door counts as nothing
        std::vector<int> place;    // per point: for the first of each line, its number in the index, to lead there from anywhere

        bool Load(std::istream& in, const Index& index)
        {
            std::string line; bool header = false;
            while (std::getline(in, line))
            {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                const auto f = Split(line, '\t');
                if (f[0] == "QAROUTE") header = f.size() > 1 && f[1] == "1";
                else if (f[0] == "N" && f.size() > 1) name = f[1];
                else if (f[0] == "P" && f.size() >= 7)
                {
                    TrailPoint p; p.pos = { std::strtof(f[1].c_str(), nullptr), std::strtof(f[2].c_str(), nullptr), std::strtof(f[3].c_str(), nullptr) };
                    p.start = f[4] == "1" || points.empty(); p.level = f[6]; p.area = index.AreaOf(p.level);
                    if (!std::isfinite(p.pos.x) || !std::isfinite(p.pos.y) || !std::isfinite(p.pos.z) || points.size() >= 50000) return false;
                    points.push_back(std::move(p));
                }
            }
            Measure();
            return header && !name.empty() && points.size() > 1 && metres.back() > 1;
        }
        void Measure()
        {
            metres.assign(points.size(), 0); place.assign(points.size(), -1);
            for (size_t i = 1; i < points.size(); ++i) metres[i] = metres[i - 1] + (points[i].start ? 0 : FlatDistance(points[i - 1].pos, points[i].pos));
        }
        void AddPlaces(Index& index) { for (size_t i = 0; i < points.size(); ++i) place[i] = points[i].start && points[i].area >= 0 ? index.AddPlace(points[i].area, points[i].pos, name) : -1; }
        size_t First(size_t i) const { while (i && !points[i].start) --i; return i; }
        size_t Last(size_t i) const { while (i + 1 < points.size() && !points[i + 1].start) ++i; return i; }
        Vec3 At(float m, size_t from, size_t to) const
        {
            for (size_t i = from + 1; i <= to; ++i)
                if (metres[i] >= m)
                {
                    const float n = metres[i] - metres[i - 1], t = n > 0 ? std::clamp((m - metres[i - 1]) / n, 0.f, 1.f) : 1;
                    const Vec3 &a = points[i - 1].pos, &b = points[i].pos; return { a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t };
                }
            return points[to].pos;
        }
    };

    // How far along a route the player is, and what to walk to next.
    struct Guide
    {
        static constexpr float kOn = 12, kHeight = 12, kBack = 25, kWindow = 150, kAhead = 18, kEnd = 12, kJoin = 20, kAway = 40; // metres
        enum class Doing { ToStart, Walking, Crossing, Done };
        struct Aim { Doing doing = Doing::ToStart; Vec3 pos; int place = -1; float left = 0; bool back = false; }; // place: lead there through doors and riftgates; back: the player left the route's area

        size_t at = 0; float done = 0; bool started = false, finished = false, left = false;
        float joinFrom = -1, joinLast = -1;

        void Restart() { *this = {}; }
        // Places on the route next to the player: called with the metres, the corner after it and how far off the line.
        template<class Use> static void Near(const Route& r, int area, const Vec3& pos, Use use)
        {
            for (size_t i = 1; i < r.points.size(); ++i)
            {
                const auto &a = r.points[i - 1], &b = r.points[i]; float t;
                if (b.start || b.area != area || a.area != area) continue;
                const float off = FromSegment(pos, a.pos, b.pos, &t); if (off > kOn) continue;
                if (std::fabs(a.pos.y + (b.pos.y - a.pos.y) * t - pos.y) > kHeight) continue;
                use(r.metres[i - 1] + (r.metres[i] - r.metres[i - 1]) * t, i, off);
            }
        }
        // More than a few steps from its start, like to a merchant in the town it starts in.
        bool Walked(const Route& r) const { return started && done >= std::min(100.f, r.metres.back() / 2); }
        // "again": coming back to the start of a finished route starts it over.
        Aim Update(const Route& r, int area, const Vec3& pos, bool again = true)
        {
            const float all = r.metres.back(); const auto& start = r.points.front();
            const float toStart = area == start.area ? FlatDistance(pos, start.pos) : 1e9f;
            if (finished)
            {
                if (toStart > kAway) left = true;
                if (!(again && left && toStart < kOn)) return { Doing::Done, r.points.back().pos, -1, 0 };
                Restart();
            }
            // Next to the route: the spot that fits best with how far we were. Going on beats going back, so a dead end is walked
            // to its end before the way out of it counts. How far off the line counts more, or the spot just passed would hold us back.
            float best = 1e9f, metres = 0; size_t corner = 0;
            float later = 1e9f; size_t laterCorner = 0;
            Near(r, area, pos, [&](float m, size_t i, float off) {
                const float gap = m - done, cost = off + .3f * (gap >= 0 ? gap : -2 * gap);
                if (started && gap >= -kBack && gap <= kWindow && cost < best) { best = cost; metres = m; corner = i; }
                if (!started && m < kJoin && cost < best) { best = cost; metres = m; corner = i; }
                if (m > done && m < later) { later = m; laterCorner = i; } });
            if (best < 1e9f) { started = true; joinFrom = -1; if (metres >= done) { done = metres; at = corner; } }
            else if (later < 1e9f)
            {
                // On a later part of the route: join there once the player really follows it, not when only crossing or coming back along it.
                if (joinFrom < 0 || later < joinLast - 2 || later > joinLast + 60) joinFrom = later;
                joinLast = later;
                if (later - joinFrom >= kJoin) { started = true; done = later; at = laterCorner; joinFrom = -1; }
            }
            else joinFrom = -1;
            if (!started) return { Doing::ToStart, start.pos, r.place.empty() ? -1 : r.place[0], all };
            const size_t from = r.First(at), to = r.Last(at); const bool atEnd = done >= r.metres[to] - kEnd;
            if (atEnd && to + 1 == r.points.size()) { finished = true; left = toStart > kAway; return { Doing::Done, r.points.back().pos, -1, 0 }; }
            if (atEnd) return { Doing::Crossing, r.points[to + 1].pos, r.place[to + 1], all - done };
            if (area != r.points[at].area) return { Doing::Crossing, r.points[from].pos, r.place[from], all - done, true }; // left the area: back to this part
            const Vec3 here = r.At(done, from, to);
            return { Doing::Walking, FlatDistance(here, pos) > kOn * 2 ? here : r.At(done + kAhead, from, to), -1, all - done };
        }
    };

    // All routes, how far along each one is, and the run: the routes picked to do one after another. The player goes to the next
    // riftgate when they feel like it, and that picks the route that starts there. One that was walked and then left for another
    // is done until the next time the character is loaded, as nothing comes back to life before that.
    struct Farm
    {
        static constexpr float kGate = 60, kJump = 60; // metres: from a riftgate to where the recording began; a move no walking explains
        std::vector<Route> routes; std::vector<Guide> guides; std::vector<size_t> run; size_t at = 0; bool locked = false;
        int lastArea = -1; Vec3 last;

        const Route* Now() const { return at < routes.size() ? &routes[at] : nullptr; }
        size_t Named(const std::string& name) const { size_t i = 0; while (i < routes.size() && routes[i].name != name) ++i; return i; }
        size_t Place(size_t i) const { return size_t(std::find(run.begin(), run.end(), i) - run.begin()); } // in the run; its size when not in it
        bool InRun(size_t i) const { return Place(i) < run.size(); }
        bool Done(size_t i) const { return i != at && InRun(i) && guides[i].Walked(routes[i]); }
        size_t DoneCount() const { return size_t(std::count_if(run.begin(), run.end(), [&](size_t i) { return Done(i); })); }
        // The next route of the run that is not done, or none.
        const Route* Next() const
        {
            const size_t n = run.size(), here = InRun(at) ? Place(at) : n - 1;
            for (size_t k = 1; k <= n; ++k) if (const size_t i = run[(here + k) % n]; i != at && !Done(i)) return &routes[i];
            return nullptr;
        }
        Guide::Aim Follow(int area, const Vec3& pos) { return guides[at].Update(routes[at], area, pos, !InRun(at) || run.size() < 2); }
        void Choose(size_t i) { if (i >= routes.size()) return; at = i; if (guides[at].finished) guides[at].Restart(); }
        // F10: through the run, done or not so a wrong press can be taken back, or through all routes without one.
        bool Step(int direction)
        {
            const size_t n = run.empty() ? routes.size() : run.size(); if (locked || !n) return false;
            const size_t to = run.empty() ? (at + n + size_t(direction)) % n : InRun(at) ? run[(Place(at) + n + size_t(direction)) % n] : Next() ? size_t(Next() - routes.data()) : run.front();
            if (to == at) return false;
            if (run.empty()) Choose(to); else at = to;
            return true;
        }
        void NewSession() { lastArea = -1; for (auto& g : guides) g.Restart(); if (!run.empty()) at = run.front(); }
        void SetRoutes(std::vector<Route> fresh, const std::string& keep, const std::vector<std::string>& picked)
        {
            std::vector<Guide> state(fresh.size());
            for (size_t i = 0; i < fresh.size(); ++i) // one that did not change carries on where it was
                if (const size_t old = Named(fresh[i].name); old < routes.size() && routes[old].metres == fresh[i].metres && routes[old].points.front().level == fresh[i].points.front().level) state[i] = guides[old];
            routes = std::move(fresh); guides = std::move(state); at = Named(keep); if (at >= routes.size()) at = 0;
            SetRun(picked);
        }
        void SetRun(const std::vector<std::string>& picked)
        {
            run.clear(); for (const auto& name : picked) if (const size_t i = Named(name); i < routes.size() && !InRun(i)) run.push_back(i);
            if (!run.empty() && !InRun(at)) at = run.front();
        }
        // After a riftgate or a door: the route that goes on here, or else the next one of the run that starts here.
        bool Arrive(int area, const Vec3& pos)
        {
            if (area < 0) return false;
            const bool jumped = lastArea >= 0 && (area != lastArea || FlatDistance(pos, last) > kJump); lastArea = area; last = pos;
            if (!jumped || locked || run.size() < 2 || !InRun(at)) return false;
            const size_t n = run.size(), here = Place(at), was = at;
            for (size_t k = 0; k < n; ++k) // home to sell and back again: not done after all
            {
                const size_t i = run[(here + k) % n]; const auto& g = guides[i]; bool on = false;
                if (g.started && !g.finished) Guide::Near(routes[i], area, pos, [&](float m, size_t, float) { on |= m > g.done - Guide::kBack && m < g.done + Guide::kBack; });
                if (on) { at = i; return at != was; }
            }
            for (size_t k = guides[at].started ? 1 : 0; k < n; ++k)
            {
                const size_t i = run[(here + k) % n]; const auto& s = routes[i].points.front();
                if (!Done(i) && s.area == area && FlatDistance(s.pos, pos) < kGate) { at = i; if (at != was) guides[at].Restart(); return at != was; }
            }
            return false;
        }
    };
}
