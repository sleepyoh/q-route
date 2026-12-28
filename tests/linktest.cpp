// The files shared with the app, run under Wine in an empty folder next to qroute.idx: linktest.exe
#include "../src/link.h"
#include <cstdio>
int failures = 0;
void Check(bool ok, const char* what) { printf("%s %s\n", ok ? "PASS" : "FAIL", what); failures += !ok; }
std::string Text(const char* name) { std::ifstream in(name, std::ios::binary); std::ostringstream o; o << in.rdbuf(); return o.str(); }
void Put(const char* name, const std::string& text) { std::ofstream(name, std::ios::binary) << text; }
int main()
{
    nav::Index index; std::ifstream in("qroute.idx", std::ios::binary); Check(index.Load(in), "index loads");
    app::Shared shared; Put("qroute-cmd.txt", "1\tmode\tfarm\n");
    app::Files files{ .dir = L".", .index = index, .shared = shared }; files.lastCommand = files.Command();
    files.Once(); Check(shared.routes && shared.routes->empty() && !shared.farm, "no routes folder is fine, and an old request is ignored");
    CreateDirectoryW(L"qroute-routes", nullptr); shared.routes.reset();
    const std::string head = "QAROUTE\t1\nN\t", walk = "\nP\t0\t0\t0\t1\t0\tLevels/Region0A001.lvl\nP\t50\t0\t0\t0\t0\tLevels/Region0A001.lvl\n";
    Put("qroute-routes/b.route", head + "Ugdenbog \xc3\xa5\xc3\xa4\xc3\xb6" + walk); Put("qroute-routes/a.route", head + "aethers" + walk); Put("qroute-routes/bad.route", "junk");
    files.Once(); Check(shared.routes && shared.routes->size() == 2 && (*shared.routes)[0].name == "aethers", "routes are read and sorted, a broken one is skipped");
    shared.routes.reset(); files.Once(); Check(!shared.routes, "nothing changed, nothing read");
    DeleteFileW(L"qroute-routes/a.route"); files.Once(); Check(shared.routes && shared.routes->size() == 1, "a deleted route goes away");
    Put("qroute-cmd.txt", "2\troute\tUgdenbog \xc3\xa5\xc3\xa4\xc3\xb6\n"); files.Once(); Check(shared.route && shared.route->ends_with("\xc3\xb6"), "choosing a route from the app");
    Put("qroute-cmd.txt", "3\tmode\tquest\n"); files.Once(); Check(shared.farm && !*shared.farm, "changing mode from the app");
    Put("qroute-run.txt", "b\na\n"); files.Once(); Check(shared.run && *shared.run == std::vector<std::string>{ "b", "a" }, "the run comes in its order"); shared.run.reset(); files.Once(); Check(!shared.run, "and only when it changes");
    std::vector<nav::TrailPoint> walked{ { { 1, 2, 3 }, 0, "L", 5, true }, { { 9, 2, 3 }, 0, "L", 6, false }, { { 9, 2, 30 }, 0, "L", 7, false } };
    shared.trail = walked; shared.trailVersion = 4; shared.status = "mode\tquest\n"; files.Once(); // the first write does not have to wait: uptime is over 2 s
    Check(Text("qroute-trail.txt").starts_with("P\t1.0\t2.0\t3.0\t1\t5\tL\n") && Text("qroute-status.txt").find("mode\tquest") != std::string::npos, "trail and status are written");
    shared.previous = walked; shared.trail.clear(); shared.trailVersion = 5; shared.newSession = true; files.Once();
    Check(Text("qroute-trail.txt").empty() && Text("qroute-trail.1.txt").size() > 40, "a new session keeps the last one");
    shared.previous.resize(1); shared.newSession = true; files.Once(); Check(Text("qroute-trail.1.txt").size() > 40, "a session without a walk does not replace it");
    fflush(stdout); return failures != 0;
}
