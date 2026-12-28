// Native checks of the walked trail.
#include "../src/trail.h"
#include <chrono>
#include <sstream>
int failures = 0;
void Check(bool ok, const char* what) { printf("%s %s\n", ok ? "PASS" : "FAIL", what); failures += !ok; }
int main()
{
    nav::Trail t;
    for (int i = 0; i <= 60; ++i) t.Add(0, "a", { i * .5f, 0, 0 }, i);
    Check(t.points.size() == 2 && t.points[0].start && t.points[1].pos.x >= 29, "a straight walk is one line");
    for (int i = 1; i <= 60; ++i) t.Add(0, "a", { 30, 0, i * .5f }, 60 + i);
    Check(t.points.size() >= 3 && t.points.size() <= 5, "a corner is kept without extra points");
    // A circle, 3 samples per second at running speed: the line has to stay close to it.
    nav::Trail c; std::vector<nav::Vec3> walked;
    for (int i = 0; i < 400; ++i) { walked.push_back({ cosf(i * .05f) * 40, 0, sinf(i * .05f) * 40 }); c.Add(0, "a", walked.back(), i); }
    float worst = 0;
    for (size_t k = 0; k + 1 < walked.size(); ++k)
    { float best = 1e9f; for (size_t i = 1; i < c.points.size(); ++i) best = std::min(best, nav::FromSegment(walked[k], c.points[i - 1].pos, c.points[i].pos)); worst = std::max(worst, best); }
    printf("     circle: %zu samples, %zu corners, at most %.2f m off\n", walked.size(), c.points.size(), worst);
    Check(worst < .8f && c.points.size() < 100, "a bend follows the walk");
    t.Clear(); t.Add(0, "a", { 0, 0, 0 }, 0); t.Add(0, "a", { 10, 0, 0 }, 1); t.Add(0, "a", { 500, 0, 0 }, 2); t.Add(0, "a", { 510, 0, 0 }, 3);
    Check(t.points.size() == 4 && t.points[2].start && !t.points[3].start, "a riftgate breaks the line");
    t.Add(1, "b", { 511, 0, 0 }, 4); Check(t.points.back().start && t.points.back().area == 1, "another area breaks the line");
    t.Add(2, "c", { 512, 0, 0 }, 5); Check(t.points.size() == 5 && t.points.back().area == 2, "a spot without a line is dropped");
    const auto v = t.version; t.Add(2, "c", { 512.5f, 0, 0 }, 6); Check(t.version == v, "standing still changes nothing");
    std::ostringstream out; nav::Write(out, { { { 1.25f, 2, -3 }, 0, "Levels/Region0A001.lvl", 1766700000, true } });
    Check(out.str() == "P\t1.2\t2.0\t-3.0\t1\t1766700000\tLevels/Region0A001.lvl\n", "text form");
    // Hours of zigzag: memory stays bounded, and it stays cheap.
    nav::Trail z; const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 60000; ++i) z.Add(0, "a", { float(i % 900), 0, float((i % 7) * 4) }, i);
    printf("     60000 steps in %.1f ms, %zu corners kept\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(), z.points.size());
    Check(z.points.size() <= nav::Trail::kMost && z.points.front().start, "a very long trail drops its oldest part");
    auto flat = [](const nav::Vec3& p) { return std::pair{ p.x, p.z }; };
    auto lines = nav::Lines(nav::Spots(t.points), 0, 100, 100, 2, 1000, flat);
    Check(lines.size() == 1 && lines[0].bx == 10, "only what is on the picture is drawn, and nothing across a riftgate");
    Check(nav::Lines(nav::Spots(t.points), 7, 100, 100, 2, 1000, flat).empty(), "another area shows no trail of this one");
    float ax = -50, ay = 50, bx = 150, by = 50; Check(nav::Clip(ax, ay, bx, by, 100, 100) && ax == 0 && bx == 100, "a line across is cut at both edges");
    ax = -50, ay = 0, bx = 0, by = -50; Check(!nav::Clip(ax, ay, bx, by, 100, 100), "a line past the corner is left out");
    const auto t1 = std::chrono::steady_clock::now(); const auto spots = nav::Spots(z.points); lines = nav::Lines(spots, 0, 900, 600, 2, 1500, flat);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
    printf("     longest trail: %zu lines in %.2f ms\n", lines.size(), ms); Check(lines.size() <= 1500 && ms < 3, "the longest trail stays cheap to draw");
    // The game skips shapes whose corners go the other way around than its own.
    bool right = true;
    for (int i = 0; i < 16; ++i)
    {
        const float a = i * .3927f; const auto q = nav::Quad({ 50, 50, 50 + cosf(a) * 20, 50 + sinf(a) * 20 }, 2); float area = 0;
        for (int k = 0; k < 4; ++k) area += q[k].x * q[(k + 1) % 4].y - q[(k + 1) % 4].x * q[k].y;
        right &= std::fabs(area / 2 - 40) < .1f;
    }
    Check(right, "lines in every direction face the screen");
    nav::Line across{ -100, 0, 100, 0 }, past{ -100, 60, 100, 60 }; Check(nav::ClipRound(across, 50) && across.ax == -50 && across.bx == 50 && !nav::ClipRound(past, 50), "lines stop at the minimap's rim");
    const auto near = nav::Around(nav::Spots({ { { 0, 0, 0 }, 0, "", 0, true }, { { 10, 0, 0 }, 0, "", 0, false }, { { 500, 0, 0 }, 0, "", 0, true }, { { 520, 0, 0 }, 0, "", 0, false } }), 0, { 0, 0, 0 }, 33, 130, { 2, 3 }, { -3, 2 });
    Check(near.size() == 1 && near[0].bx == 20 && near[0].by == 30, "the minimap shows what is near, turned like the map");
    const auto t2 = std::chrono::steady_clock::now(); for (int i = 0; i < 50; ++i) nav::Around(spots, 0, { 450, 0, 12 }, 33, 130, { 2, 3 }, { -3, 2 });
    const double each = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t2).count() / 50; printf("     longest trail on the minimap: %.3f ms\n", each); Check(each < .3, "and is cheap enough for every frame");
    return failures != 0;
}
