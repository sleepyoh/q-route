// Native checks of farm routes, against the index and walking map built from the installed game.
#include "../src/farm.h"
#include <chrono>
#include <fstream>
#include <sstream>
int failures = 0;
void Check(bool ok, const char* what) { printf("%s %s\n", ok ? "PASS" : "FAIL", what); failures += !ok; }
using nav::Guide; using D = Guide::Doing;
int main(int argc, char** argv)
{
    nav::Index index; std::ifstream in(argv[1]); Check(argc > 2 && index.Load(in), "index loads");
    std::ifstream ground(argv[2], std::ios::binary); Check(index.LoadWalk(ground), "walking map loads");
    const std::string outside = "Levels/Region0A001.lvl", cave = "Levels/Undergrounds/RegionUG_CaveBurial_A02.lvl";
    const int a = index.AreaOf(outside), b = index.AreaOf(cave); Check(a >= 0 && b >= 0 && a != b, "two areas to test with");
    auto text = [&](std::vector<std::tuple<float, float, int, std::string>> list) {
        std::ostringstream o; o << "QAROUTE\t1\nN\tTest run\nT\tnote for the app\n"; for (auto& [x, z, s, l] : list) o << "P\t" << x << "\t0\t" << z << "\t" << s << "\t0\t" << l << "\n"; return o.str(); };
    auto load = [&](const std::string& s, nav::Route& r) { std::istringstream i(s); return r.Load(i, index); };
    // East 200 m, a 50 m dead end to the north and back, 100 m further east; then through a door for 100 m more.
    nav::Route r; Check(load(text({ { 0, 0, 1, outside }, { 200, 0, 0, outside }, { 200, 50, 0, outside }, { 200, 0, 0, outside }, { 300, 0, 0, outside },
        { 1200, 0, 1, cave }, { 1300, 0, 0, cave } }), r) && r.name == "Test run", "a route file loads");
    Check(r.metres.back() == 500, "a door in the route adds no metres");
    nav::Route bad; Check(!load("junk", bad) && !load(text({ { 0, 0, 1, outside } }), bad), "broken files are refused");
    Guide g; auto p = g.Update(r, a, { -300, 0, 0 });
    Check(p.doing == D::ToStart && p.pos.x == 0, "away from it: go to the start");
    auto walk = [&](float x0, float z0, float x1, float z1, int area) {
        const float n = std::hypot(x1 - x0, z1 - z0); for (float d = 0; d <= n; d += 2.5f) p = g.Update(r, area, { x0 + (x1 - x0) * d / n, 0, z0 + (z1 - z0) * d / n }); };
    walk(-20, 3, 100, 3, a); Check(p.doing == D::Walking && std::fabs(p.pos.x - 118) < 4 && std::fabs(p.left - 400) < 4, "along it: a bit ahead");
    walk(100, 3, 100, 60, a); Check(p.doing == D::Walking && std::fabs(p.pos.x - 100) < 15 && p.pos.z == 0, "wandered off: back to where it was left");
    walk(100, 60, 100, 3, a); walk(100, 3, 200, 0, a); Check(p.pos.z > 10, "the dead end is not skipped");
    walk(200, 0, 200, 48, a); walk(200, 48, 200, 20, a); Check(p.pos.z < 10, "and then the way out of it");
    walk(200, 20, 200, 0, a); walk(200, 0, 296, 0, a); Check(p.doing == D::Crossing && p.pos.x == 1200, "at the door: the other side is next");
    walk(1200, 0, 1250, 0, b); Check(p.doing == D::Walking && std::fabs(p.left - 50) < 4, "the route goes on behind the door");
    p = g.Update(r, a, { 5000, 0, 0 }); Check(p.doing == D::Crossing && p.pos.x == 1200, "sent back to another area: return to that part");
    walk(1250, 0, 1299, 0, b); Check(p.doing == D::Done, "finished at the last point");
    p = g.Update(r, a, { 150, 0, 0 }); Check(p.doing == D::Done, "stays finished on the way back");
    walk(10, 0, 30, 0, a); Check(p.doing == D::Walking && p.left > 450, "walking it again starts over");
    g.Restart(); walk(280, 0, 210, 0, a); Check(p.doing == D::ToStart, "coming back along it is not following it");
    g.Restart(); walk(60, 0, 100, 0, a); Check(p.doing == D::Walking && std::fabs(p.left - 400) < 6, "joining halfway works");
    g.Restart(); walk(60, -40, 60, 40, a); Check(p.doing == D::ToStart, "crossing it is not joining it");

    // Like real recordings: a corner every few metres, winding up in a small room, walked a little beside the line.
    {
        std::vector<std::tuple<float, float, int, std::string>> list; for (int i = 0; i < 40; ++i) list.push_back({ 14 * cosf(i * .25f), 14 * sinf(i * .25f) + i * .5f, i == 0, cave });
        nav::Route q; load(text(list), q); nav::Guide h; nav::Guide::Aim aim; float lag = 0;
        for (size_t i = 0; i < q.points.size(); ++i) { const auto& at = q.points[i].pos; aim = h.Update(q, b, { at.x + 1.5f, 0, at.z - 1 }); if (aim.doing == D::Walking) lag = std::max(lag, std::fabs(q.metres[i] - h.done)); }
        printf("     %.0f m in a small room: at most %.1f m behind\n", q.metres.back(), lag); Check(lag < 6 && aim.doing == D::Done, "a winding route is followed closely and gets finished");
    }

    // A run: going to a gate picks the route there, nothing else does.
    {
        auto route = [&](const char* name, float x) { nav::Route q; load(text({ { x, 0, 1, outside }, { x + 400, 0, 0, outside } }), q); q.name = name; return q; };
        const std::vector all{ route("a", 0), route("b", 1000), route("c", 2000), route("d", 3000) };
        nav::Farm f; auto fresh = [&](std::vector<nav::Route> r, std::vector<std::string> run) { f = {}; f.SetRoutes(std::move(r), "a", run); };
        auto go = [&](float x0, float x1, float z = 0, int area = -2) { for (float x = x0; x <= x1; x += 2.5f) { f.Arrive(area == -2 ? a : area, { x, 0, z }); f.Follow(area == -2 ? a : area, { x, 0, z }); } };
        auto now = [&] { return f.Now()->name; }; auto next = [&] { return f.Next() ? f.Next()->name : "-"; };
        fresh(all, { "a", "b", "c", "gone" }); Check(f.run.size() == 3 && now() == "a" && next() == "b", "a run of three; a route that is gone is left out");
        go(0, 200); go(-3000, -3000); Check(now() == "a" && next() == "b", "going home changes nothing");
        go(200, 300); Check(now() == "a" && f.guides[0].done > 290, "back again: it goes on");
        go(1040, 1040); Check(now() == "b" && next() == "c", "at the next gate: that route"); go(1000, 1400); Check(now() == "b" && f.guides[1].finished, "walked to the end it stays");
        Check(f.Done(0) && !f.Done(1) && f.DoneCount() == 1, "the first is done, the one of now not yet");
        go(0, 10); Check(now() == "b" && next() == "c", "the gate of a done one picks nothing");
        go(2010, 2010); Check(now() == "c" && next() == "-" && f.DoneCount() == 2, "on the last one nothing is next");
        go(2010, 2400); go(-3000, -3000); go(2000, 2010); Check(now() == "c" && f.guides[2].finished, "past its start on the way home it stays finished");
        go(3000, 3000); Check(now() == "c", "a route that is not in the run is left alone");
        f.Step(-1); Check(now() == "b" && f.DoneCount() == 2 && f.guides[1].finished, "looking back with Shift+F10 loses nothing"); f.Step(1); Check(now() == "c" && f.DoneCount() == 2, "and forward again");
        f.NewSession(); Check(now() == "a" && f.DoneCount() == 0 && next() == "b", "loading in: nothing is done");
        go(0, 200); go(2000, 2100); Check(now() == "c" && next() == "b" && f.Done(0), "out of order: the skipped one is next");
        f.Step(-1); f.Step(-1); go(200, 210); Check(now() == "a" && !f.Done(0) && f.Done(2), "a done one can be gone on with");
        f.NewSession(); go(0, 10); f.Step(1); Check(!f.Done(0), "only standing at its start is not done"); f.Step(1);
        f.locked = true; go(1000, 1000); Check(now() == "c" && !f.Step(1), "locked: it stays"); f.locked = false;
        go(-3000, -3000); go(-1, -1, 0, -1); go(1000, 1000); Check(now() == "b", "also with a moment of nowhere while loading");
        f.Step(1); go(1000, 1010); Check(now() == "c", "F10 at a gate is not changed back by it"); f.Step(-1); Check(now() == "b", "Shift+F10 goes back"); f.Step(-1); f.Step(-1); Check(now() == "c", "round and round");
        f.NewSession(); go(1000, 1000); Check(now() == "a", "loading in starts with the first");
        // Home is where another one starts, like a town.
        fresh({ route("a", 0), route("t", -3000) }, { "a", "t" }); go(0, 200); go(-2990, -2985); Check(now() == "t", "home at the gate of another one shows that"); Check(f.Done(0), "as if done"); go(-2985, -2930); go(200, 210); Check(now() == "a" && f.guides[0].done > 200 && f.DoneCount() == 0, "and back again the one that was left, with nothing done");
        go(210, 300); go(-3000, -2800); go(0, 0); Check(now() == "t" && next() == "-", "then the town one, and the first is done");
        // Two from the same gate.
        fresh({ route("a", 0), route("b", 5) }, { "a", "b" }); go(-3000, -3000); go(0, 0); Check(now() == "a", "same gate: first the first"); go(0, 200); go(-3000, -3000); go(0, 0); Check(now() == "b", "then the second");
        // One that starts beside the middle of another.
        nav::Route mid; load(text({ { 200, 20, 1, outside }, { 200, 400, 0, outside } }), mid); mid.name = "m";
        fresh({ route("a", 0), mid }, { "a", "m" }); go(0, 200); go(200, 200, 18); go(200, 300); Check(now() == "a", "walking past the start of another one is nothing");
        fresh(all, { "a", "b" }); go(0, 200); f.Choose(3); go(3000, 3100); Check(now() == "d" && next() == "b" && f.Done(0), "a route chosen outside the run is followed alone"); f.Step(1); Check(now() == "b", "F10 goes back to what is left of the run"); f.Step(-1);
        auto more = all; more.insert(more.begin(), route("0", 5000)); f.SetRoutes(more, now(), { "a", "b" }); Check(now() == "a" && f.guides[1].done > 190, "saving a new route keeps the place");
        f.SetRun({}); Check(next() == "-", "no run, no next"); f.Step(-1); Check(now() == "0", "without a run F10 goes through all"); go(1000, 1000); Check(now() == "0", "and gates change nothing");
        f.SetRun({ "a" }); Check(now() == "a" && next() == "-" && !f.Step(1), "a run of one");
        nav::Farm none; Check(!none.Step(1) && !none.Arrive(a, {}) && !none.Now() && !none.Next(), "no routes at all"); none.NewSession();
    }

    // Leading to a route from elsewhere, with real doors, riftgates and ground.
    const auto before = index.targets.size(); const nav::Vec3 crossing{ 82, 7, 44 };
    nav::Route far; load(text({ { 1250, -440, 1, cave }, { 1260, -430, 0, cave } }), far); far.AddPlaces(index);
    Check(far.place[0] == int(before) && far.place[1] == -1, "only starts of lines become places");
    const nav::Reach reach(index, a, crossing); auto goal = reach.To(index.targets[far.place[0]], "route", 0);
    Check(goal.Walkable() && !goal.via.empty(), "the start in a cave is reached through a door"); printf("     via %s, about %.0f m\n", goal.via.c_str(), goal.cost);
    const auto rift = nav::BestRift(index, { &index.targets[far.place[0]] }, [](const std::string&) { return true; });
    Check(rift.rift != nullptr, "and has a riftgate"); if (rift.rift) printf("     %s, then %.0f m\n", rift.rift->name.c_str(), rift.cost);
    // The shortcut in AddPlace has to agree with measuring everything again.
    auto quick = index.fromDoor; auto quickRift = index.fromRift; index.Measure(); float worst = 0;
    for (size_t i = 0; i < quick.size(); ++i) { if (quick[i].targets.size() != index.fromDoor[i].targets.size()) { worst = 1e9f; break; } for (size_t k = 0; k < quick[i].targets.size(); ++k) if (quick[i].targets[k] != index.fromDoor[i].targets[k]) worst = std::max(worst, std::fabs(quick[i].targets[k] - index.fromDoor[i].targets[k])); }
    for (size_t i = 0; i < quickRift.size(); ++i) if (quickRift[i].targets.size() != index.fromRift[i].targets.size()) worst = 1e9f;
    printf("     largest difference %.2f m\n", worst); Check(worst < 5, "added places are measured like the others");
    const auto t0 = std::chrono::steady_clock::now(); index.RemovePlaces(); Check(index.targets.size() == before, "places are removed again");
    for (int i = 0; i < 30; ++i) index.AddPlace(a, crossing, "x");
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 30; printf("     %.2f ms per place\n", ms); Check(ms < 10, "adding a place is quick");
    index.RemovePlaces(); Check(index.targets.size() == before && index.fromDoor[0].targets.size() <= before, "and removed again");
    return failures != 0;
}
