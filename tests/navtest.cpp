// Native checks of routing and selection against the index built from the installed game.
#include "../src/nav.h"
#include <chrono>
#include <cstdio>
#include <fstream>
#include <sstream>
int failures = 0;
void Check(bool ok, const char* what) { printf("%s %s\n", ok ? "PASS" : "FAIL", what); failures += !ok; }
int main(int argc, char** argv)
{
    nav::Index index; std::ifstream in(argv[1]);
    Check(index.Load(in), "index loads");
    const bool walking = argc > 2; // second argument: the walking map
    if (walking) { std::ifstream ground(argv[2], std::ios::binary); Check(index.LoadWalk(ground), "walking map loads"); }
    const nav::Vec3 crossing{ 82, 7, 44 };
    const int dc = index.AreaOf("Levels/Region0A001.lvl");
    Check(dc >= 0 && index.AreaOf("Region0A001.lvl") == dc && index.AreaOf("nowhere.lvl") == -1, "level lookup");
    auto none = [](const std::string&) { return false; };
    // One tracked quest in one step, with these objectives still open.
    auto on = [](const std::string& quest, uint32_t task, std::set<int> open = { 0 }) { return nav::Quests{ { quest, { true, { { task, open } } } } }; };
    const std::string waking = "quests/mq_wakingtomisery.qst";
    auto g = nav::Plan(index, dc, crossing, on(waking, 2761420800u), none);
    Check(g.size() == 1 && g[0].label == "Kyzogg the Reanimator" && !g[0].via.empty(), "dungeon boss is routed through a door");
    if (!g.empty()) printf("     via %s at %.0f %.0f, about %.0f m\n", g[0].via.c_str(), g[0].next.x, g[0].next.z, g[0].cost);
    Check(!g.empty() && nav::FlatDistance(g[0].next, { -56.9f, 0, -343.1f }) < 60, "that door is the Burial Hill entrance");
    g = nav::Plan(index, index.AreaOf("Levels/Undergrounds/RegionUG_CaveBurial_A02.lvl"), { 1250, 0, -440 }, on(waking, 2761420800u), none);
    Check(g.size() == 1 && g[0].via.empty(), "inside the cave it points at the boss");
    g = nav::Plan(index, dc, crossing, on(waking, 1064558272u), none);
    Check(g.size() == 1 && nav::FlatDistance(g[0].final, { 81.8f, 0, 44.3f }) < 1, "Bourbon at his first location");
    g = nav::Plan(index, dc, crossing, on(waking, 1064558272u), [](const std::string& t) { return t == "DC_BOURBON_OFFICE"; });
    Check(g.size() == 1 && nav::FlatDistance(g[0].final, { 60.6f, 0, 58.6f }) < 1, "Bourbon in his office after the token");
    g = nav::Plan(index, index.AreaOf("Levels/Undergrounds/RegionUG_CaveBurial_A02.lvl"), { 1250, 0, -440 }, on(waking, 1064558272u), none);
    Check(g.size() == 1 && !g[0].via.empty(), "returning from the cave leads to the exit");
    auto both = on("gdx9/" + waking, 1064558272u); both.begin()->second.tasks[2761420800u] = { 0 };
    g = nav::Plan(index, dc, crossing, both, none);
    Check(g.size() == 2 && g[0].cost <= g[1].cost, "path prefixes match, nearest first");
nav::Selection s; Check(s.Pick(g) == &g[0], "nearest goal is picked"); s.Lock(g); s.Lock(g); Check(!s.pinned, "locking twice unlocks");
    {
        // Three made-up goals; the walk changes their distances.
        auto goal = [](const char* quest, float cost, uint32_t task = 1) { nav::Goal x; x.quest = quest; x.task = task; x.cost = cost; return x; };
        nav::Selection k; std::vector<nav::Goal> w{ goal("a", 30), goal("b", 200), goal("c", 500) };
        auto at = [&](const char* quest) { const auto* p = k.Pick(w); return p && p->quest == quest; };
        Check(at("a"), "starts at the nearest"); k.Step(w, 1); Check(at("b") && !k.pinned, "next steps on without locking");
        k.Step(w, 1); Check(at("c"), "next again"); k.Step(w, 1); Check(at("a"), "next wraps around");
        k.Step(w, -1); Check(at("c"), "previous wraps around"); k.Step(w, -1); Check(at("b"), "previous steps back");
        Check(at("b") && at("b"), "the skipped goal next to you does not take over");
        w = { goal("a", 100), goal("b", 130), goal("c", 430) }; Check(at("b"), "still there while walking");
        w = { goal("c", 40), goal("b", 90), goal("a", 160) }; Check(at("c"), "coming close to another goal picks that one up");
        k.Step(w, 1); Check(at("b"), "stepping away from it"); w = { goal("c", 95), goal("b", 100) }; at("b");
        w = { goal("c", 50), goal("b", 140) }; Check(at("c"), "a skipped goal counts again after leaving it");
        w = { goal("a", 10), goal("b", 300), goal("b", 400, 2) }; k = {}; at("a"); k.Step(w, 1); at("b"); k.Lock(w);
        w = { goal("a", 5), goal("c", 8), goal("b", 700) }; Check(at("b") && k.pinned, "a locked goal stays whatever is close");
        w = { goal("a", 5), goal("b", 700, 2) }; Check(at("b") && k.task == 2, "the lock follows the quest to its next step");
        k.Lock(w); Check(at("a"), "unlocking goes back to the nearest");
        k.Step(w, 1); at("b"); w = { goal("a", 5) }; Check(at("a"), "a finished goal lets go");
        w.clear(); k.Step(w, 1); k.Lock(w); Check(!k.Pick(w) && !k.pinned, "nothing to step through");
        const float inf = std::numeric_limits<float>::infinity(); w = { goal("a", 20), goal("b", inf) }; k = {}; at("a"); k.Step(w, 1); Check(at("b"), "a goal only a riftgate reaches can be stepped to");
    }

    // Do the work first, talk to the NPC last. Player in Kurnhold, right next to the quest givers.
    const std::string h = "quests/gdareah/", heart = h + "sq_03_blackheart.qst", ritual = h + "mq_06_ritualofcleansing.qst";
    const int kurnhold = index.AreaOf("Levels/Region0K043.lvl"); const nav::Vec3 there{ -7544, 21, -940 };
    auto to = [&](const nav::Quests& q, const nav::HasToken& has) { const auto p = nav::Plan(index, kurnhold, there, q, has); return p.empty() ? std::string("nothing") : p[0].label; };
    auto expect = [&](const std::string& got, const std::string& want, const char* what) { if (got != want) printf("     got %s\n", got.c_str()); Check(got == want, what); };
    expect(to(on(heart, 2733692160u, { 0, 1 }), none), "Drudd Blackheart", "A Black Heart: Blackheart before his heart is taken");
    expect(to(on(heart, 2733692160u, { 1 }), none), "Horth of the Bloodragers", "A Black Heart: Horth once you have it");
    // Reported in game: standing near the shrine, it led there before the heirloom that has to be brought to it was found.
    const std::string chilling = h + "sq_11_chillingend.qst";
    {
        const int peaks = index.AreaOf("Levels/Region0K102.lvl"); const nav::Vec3 shrine{ -8970, 85, -3400 };
        auto first = nav::Plan(index, peaks, shrine, on(chilling, 864756096u, { 0, 1 }), none);
        Check(first.size() == 1 && first[0].label == "Arvin's Corpse", "A Chilling End: the heirloom first, even next to the shrine");
        auto then = nav::Plan(index, peaks, shrine, on(chilling, 864756096u, { 1 }), none);
        Check(then.size() == 1 && then[0].label == "Midwinter Shrine", "A Chilling End: the shrine once you have it");
        // Reported in game: Aurora Peaks is nearer as the crow flies, but the walk from there is a long U.
        const auto rift = nav::BestRift(index, nav::Places(index, on(chilling, 864756096u, { 1 }), chilling, 864756096u, none), [](const std::string&) { return true; });
        if (rift.rift) printf("     shrine from %s, about %.0f m\n", rift.rift->name.c_str(), rift.cost);
        Check(rift.rift && rift.rift->name == (walking ? "Pilgrim's Rest Rift" : "Aurora Peaks Rift"), "A Chilling End: riftgate with the shortest walk to the shrine");
        if (walking)
        {
            const auto field = index.walk.Field(index.walk.Nearest({ -8974.3f, 85.5f, -3404.3f }));
            const int node = index.walk.Nearest({ -9092.6f, 102.6f, -3330.5f });
            const float peaksWalk = field[node - index.walk.pieces[index.walk.nodes[node].piece].first];
            Check(peaksWalk > 250 && peaksWalk < 320, "the walk from Aurora Peaks is about twice the straight line");
            std::istringstream broken("WALK and then nonsense"); nav::Walk bad; Check(!bad.Load(broken) && bad.nodes.empty(), "a damaged walking map is refused");
        }
        // For every such step: never the later place while the item can be fetched, never nothing at all.
        int waits = 0, wrong = 0;
        for (const auto& [quest, tasks] : index.quests) for (const auto& [task, step] : tasks) for (const auto& [later, items] : step.waits)
        {
            ++waits; std::set<int> open{ later }; open.insert(items.begin(), items.end());
            bool early = false; std::set<const nav::Target*> fetch;
            for (int item : items) if (const auto it = step.targets.find(item); it != step.targets.end()) for (int i : it->second) fetch.insert(&index.targets[i]);
            // Some items only turn up after a story event: play it as the moment the first of them is there.
            std::vector<std::string> held; if (!fetch.empty()) held = (*fetch.begin())->need;
            auto story = [&](const std::string& t) { return std::find(held.begin(), held.end(), t) != held.end(); };
            const auto got = nav::Places(index, on(quest, task, open), quest, task, story);
            if (!fetch.empty()) for (const auto* t : got) early |= !fetch.count(t);
            const auto after = nav::Places(index, on(quest, task, { later }), quest, task, none);
            if (early || (got.empty() && !fetch.empty()) || (after.empty() && step.targets.count(later))) { ++wrong; printf("     %s %u %d early %d\n", quest.c_str(), task, later, early); }
        }
        printf("     %d places wait for an item\n", waits);
        Check(waits >= 15 && !wrong, "places that need an item wait for it, and show once you have it");
    }
    // Reported in game: two essences are needed, but the mark stayed on the golem already killed.
    {
        const std::string bog = h + "mq_06a_ugdenbog.qst"; const int area = index.AreaOf("Levels/Region0H076.lvl"); nav::Index copy = index;
        nav::Vec3 at{ -1535, 7, -3313 }; uint64_t now = 1000; std::set<std::pair<int, int>> stops; bool forward = true, held = false;
        auto next = [&] { return nav::Plan(copy, area, at, on(bog, 2733692160u, { 0 }), none); };
        const auto first = next(); Check(first.size() == 1 && nav::FlatDistance(first[0].final, { -1478.4f, 0, -3291.7f }) < 1, "Ugdenbog: nearest golem first");
        for (int stop = 0; stop < 6; ++stop)
        {
            const auto goal = next()[0].final; at = goal; forward &= stops.insert({ int(goal.x), int(goal.z) }).second;
            copy.visits.Update(area, at, { goal }, now); held |= nav::FlatDistance(next()[0].final, goal) > 1; // not while just arriving
            now += 13000; copy.visits.Update(area, at, { goal }, now);
        }
        Check(forward && !held && stops.size() == 6, "Ugdenbog: every golem place in turn, none twice");
        Check(nav::FlatDistance(next()[0].final, first[0].final) < 1, "Ugdenbog: starts over with the first once all were seen");
        copy.visits = {}; copy.visits.Update(area, first[0].final, { first[0].final }, 1000); copy.visits.Update(area, { -1535, 7, -3313 }, {}, 2000);
        Check(copy.visits.done.size() == 1, "leaving a place counts as visited");
        copy.visits.Update(area, at, {}, 2000 + 900001); Check(copy.visits.done.empty(), "visits are forgotten after a while");
        copy.visits.done = { { copy.AreaOf("Levels/Region0B057.lvl"), { -967.6f, 28, 262.5f }, 5 } };
        auto wound = nav::Plan(copy, index.AreaOf("Levels/Region0B057.lvl"), { -954, 28, 257 }, on(h + "sq_kurn_01_oldwounds.qst", 352436320u, { 0 }), none);
        Check(wound.size() == 1 && wound[0].label == "Jonny the Scar", "an only place stays marked after a visit");
    }
    // Reported in game: with Jonny's part in hand the mark stayed on Jonny, because the part sold by a merchant had no known place.
    const std::string wounds = h + "sq_kurn_01_oldwounds.qst";
    expect(to(on(wounds, 352436320u, { 0 }), none), "Jonny the Scar", "Old Wounds: Jonny for the first part");
    expect(to(on(wounds, 352436320u, { 1 }), none), "Human Remains", "Old Wounds: the bones for the second");
    expect(to(on(wounds, 352436320u, { 2 }), none), "Benevald", "Old Wounds: the merchant who sells the third");
    expect(to(on(wounds, 352436320u, { 3 }), none), "Tomakar the Lost", "Old Wounds: Tomakar for the fourth");
    {
        auto left = nav::Plan(index, index.AreaOf("Levels/Region0B057.lvl"), { -954, 28, 257 }, on(wounds, 352436320u, { 1, 2, 3, 4 }), none);
        Check(!left.empty() && left[0].label != "Jonny the Scar" && left[0].label != "Thane Vilgar", "Old Wounds: from Jonny on to a part still missing");
        if (!left.empty()) printf("     next: %s\n", left[0].label.c_str());
    }
    auto rite = on(ritual, 1708042880u, { 0, 1, 2, 3 });
    expect(to(rite, none), "Witra of the Storm Spears", "Ritual of Cleansing: nearest apprentice while none of their quests has begun");
    rite[h + "mq_06a_ugdenbog.qst"] = { false, { { 2733692160u, { 0, 1, 2 } } } };
    rite[h + "mq_06b_korvan.qst"] = { false, { { 2889666048u, { 0, 1 } } } };
    auto voidDone = [](const std::string& t) { return t == "AREAH_RITUAL_VOID_COMPLETE"; };
    auto places = nav::Places(index, rite, ritual, 1708042880u, voidDone);
    auto has = [&](const char* name) { return std::any_of(places.begin(), places.end(), [&](const auto* t) { return t->label == name; }); };
    Check(has("Bargoll, the Mouldering Mound") && has("Brazier of the First Flame"), "Ritual of Cleansing: leads to what its two open quests need");
    Check(std::none_of(places.begin(), places.end(), [](const auto* t) { return t->kind == "talk"; }), "Ritual of Cleansing: no apprentices while there is work left");
    rite[h + "mq_06a_ugdenbog.qst"].tasks[2733692160u] = { 2 }; rite[h + "mq_06b_korvan.qst"].tasks[2889666048u] = { 1 };
    places = nav::Places(index, rite, ritual, 1708042880u, voidDone);
    Check(places.size() == 2 && has("Koryn Earthurn") && has("Talgir the Druid"), "Ritual of Cleansing: back to the apprentices once the items are found");
    // For every step in the game: with work left it may only lead to the closing NPC when the index has nothing else for that work.
    int steps = 0, wrong = 0;
    for (const auto& [quest, tasks] : index.quests) for (const auto& [task, step] : tasks)
    {
        if (!task || step.talk.empty()) continue;
        std::set<int> open(step.talk); for (const auto& [o, _] : step.targets) open.insert(o); for (const auto& [o, _] : step.follow) open.insert(o);
        if (open.size() == step.talk.size()) continue;
        ++steps;
        std::set<const nav::Target*> closing, work;
        for (const auto& [o, list] : step.targets) for (int i : list) (step.talk.count(o) ? closing : work).insert(&index.targets[i]);
        for (const auto* t : nav::Places(index, on(quest, task, open), quest, task, none)) if (closing.count(t) && !work.count(t)) { ++wrong; break; }
    }
    printf("     %d steps with both work and a closing talk\n", steps); Check(steps > 50 && !wrong, "no step leads to its closing talk while work is left");
    // Farming spots: the mark stays while the player hunts around the riftgate, though it has been visited.
    {
        const std::string wrongs = "quests/bountiesgdx3/bq_av07.qst"; const nav::Vec3 gate{ -3127.86f, 28.59f, -4224.99f };
        const int hill = index.AreaOf("Levels/Region0I042.lvl");
        const auto spots = index.quests.at(wrongs).at(3703362560u).targets.at(0);
        g = nav::Plan(index, hill, { gate.x + 30, gate.y, gate.z }, on(wrongs, 3703362560u), none);
        Check(spots.size() == 3 && g.size() == 1 && g[0].kind == "area" && nav::FlatDistance(g[0].final, gate) < 1, "farming: the nearest good spot is marked");
        const auto visits = index.visits; index.visits.done.push_back({ hill, gate, 1 });
        g = nav::Plan(index, hill, { gate.x + 30, gate.y, gate.z }, on(wrongs, 3703362560u), none);
        Check(g.size() == 1 && nav::FlatDistance(g[0].final, gate) < 1, "farming: the mark stays after a visit"); index.visits = visits;
    }
    // Reported in game: the star sat on the wall beside this door, at the spot where you arrive from the other side.
    const int lodge = index.AreaOf("Levels/UndergroundsH/BlackLodge_01.lvl");
    g = nav::Plan(index, lodge, { -5430, 0, -2100 }, on(h + "sq_16_blacklodge.qst", 2733692160u), [](const std::string& t) { return t == "AREAH_BLACKLODGE_ROOM01"; });
    Check(g.size() == 1 && g[0].via.empty() && g[0].label.starts_with("Room 1"), "Black Lodge: the riddle in the first room before its door");
    g = nav::Plan(index, lodge, { -5430, 0, -2100 }, on(h + "sq_16_blacklodge.qst", 2733692160u), [](const std::string& t) { return t.starts_with("AREAH_BLACKLODGE_RIDDLE0") && t.ends_with("_PASSED"); });
    Check(g.size() == 1 && std::min(nav::FlatDistance(g[0].next, { -5444.2f, 0, -2114 }), nav::FlatDistance(g[0].next, { -5441.2f, 0, -2129.4f })) < 1, "Black Lodge: the mark is on the door itself");
    // Reported in game: an ice wall blocks the way. It takes meat and a sphere, the altar, the wall, and only then the camp.
    {
        const std::string ally = h + "sq_kurn_02_oldalliances.qst", meat = "item:records/items/questitems/quest_areah_taintedmeat.dbr*10",
            inert = "item:records/items/crafting/materials/craft_sphereinactive.dbr", magma = "item:records/items/crafting/materials/craft_sphereactive.dbr";
        const int area = index.AreaOf("Levels/Region0K063.lvl"); const nav::Vec3 at{ -7679, 65, -2050 };
        auto labels = [&](std::set<std::string> have) {
            std::set<std::string> out;
            for (const auto* t : nav::Places(index, on(ally, 3340795904u, { 0, 1 }), ally, 3340795904u, [&](const std::string& t) { return have.count(t) != 0; })) out.insert(t->label);
            return out; };
        using Set = std::set<std::string>;
        const std::string A = "Tainted Meat (10)", B = "Inert Sphere", C = "Purifying Altar: offer sphere and meat", D = "Glacier: walk up with the Magma Sphere";
        Check(labels({}) == Set{ A, B }, "Old Alliances: meat and sphere first");
        Check(labels({ meat }) == Set{ B } && labels({ inert }) == Set{ A }, "Old Alliances: then the one still missing");
        Check(labels({ meat, inert }) == Set{ C }, "Old Alliances: then the altar");
        Check(labels({ magma }) == Set{ D } && labels({ magma, meat, inert }) == Set{ D }, "Old Alliances: then the ice wall");
        auto r = nav::Plan(index, area, at, on(ally, 3340795904u, { 0, 1 }), [](const std::string& t) { return t == "GLACIER_DRANGHOUL"; });
        Check(r.size() == 1 && nav::FlatDistance(r[0].final, { -7512, 0, -2540 }) < 90, "Old Alliances: the camp once the wall is gone");
        r = nav::Plan(index, area, at, on(ally, 3605923584u), none);
        Check(r.size() == 1 && r[0].label == "Trial of Blood" && nav::FlatDistance(r[0].final, { -7473, 0, -2555 }) < 5, "Old Alliances: the blood ring for the trial");
    }
    // Bosses that only appear at the end of a scripted wave fight.
    const std::string war = h + "sq_kurn_03_legacyofwar.qst";
    places = nav::Places(index, on(war, 780348480u, { 0, 1 }), war, 780348480u, none);
    Check(places.size() == 2 && has("Vok Bloodspill") && has("Jaha Rhinhorn"), "Legacy of War: both lieutenants have a place");
    places = nav::Places(index, on(war, 780348480u, { 1 }), war, 780348480u, none);
    Check(places.size() == 1 && has("Jaha Rhinhorn"), "Legacy of War: only the lieutenant that is left");
    Check(nav::Plan(index, -1, crossing, on(waking, 1u), none).empty(), "unknown map gives nothing");
    Check(index.rifts.size() == 72 && index.sections.size() >= 18, "riftgates and map sections load");
    auto any = [](const std::string&) { return true; };
    const auto boss = nav::Places(index, on(waking, 2761420800u), waking, 2761420800u, none);
    auto rift = nav::BestRift(index, boss, any);
    Check(rift.rift != nullptr, "a riftgate is found for the dungeon boss");
    if (rift.rift) printf("     %s, then about %.0f m\n", rift.rift->name.c_str(), rift.cost);
    const auto taken = rift.rift ? rift.rift->uid : "";
    auto other = nav::BestRift(index, boss, [&](const std::string& u) { return u != taken; });
    Check(other.rift && other.rift->uid != taken && other.cost >= rift.cost, "a locked riftgate is never suggested");
    Check(!nav::BestRift(index, boss, none).rift, "no unlocked riftgates gives no suggestion");
    // The three tracked quests from the first play session that could not be reached on foot.
    nav::Quests lost = on("quests/gdareae/sq_cleansethecorruption.qst", 3964424192u);
    lost.merge(on("quests/gdareag/sq_13_riggsquest_01.qst", 1011275136u)); lost.merge(on("quests/gdareah/mq_06a_ugdenbog.qst", 2733692160u));
    for (const auto& x : nav::Plan(index, index.AreaOf("Levels/Region0K043.lvl"), { -7544, 21, -940 }, lost, none))
    {
        const auto r = nav::BestRift(index, nav::Places(index, lost, x.quest, x.task, none), any);
        printf("     %s: %s%s\n", x.label.c_str(), x.Walkable() ? "on foot, or " : "only by ", r.rift ? r.rift->name.c_str() : "nothing");
        Check(r.rift != nullptr, "that quest gets a riftgate");
    }
    // Reported in game: from Glacier's Edge the way to Kurnhold went through the locked beaver grotto.
    {
        const int peaks = index.AreaOf("Levels/Region0K102.lvl");
        Check(std::none_of(index.doors.begin(), index.doors.end(), [&](const auto& d) { return d.fromArea == peaks && nav::FlatDistance(d.from, { -8964.8f, 0, -3311.7f }) < 5; }), "the beaver grotto is no way through");
        Check(peaks >= 0 && nav::BestRift(index, nav::Places(index, on("quests/gdareah/mq_06_ritualofcleansing.qst", 1708042880u, { 0, 3 }), "quests/gdareah/mq_06_ritualofcleansing.qst", 1708042880u, none), any).rift->name == "Kurnhold Rift", "and Witra is found by the Kurnhold riftgate");
    }
    // Reported in game: the Bastion of Chaos is reached by a red rift in the Necropolis.
    {
        const auto gate = [&](const char* name) { return *std::find_if(index.rifts.begin(), index.rifts.end(), [&](const auto& x) { return x.name == name; }); };
        const auto bastion = on("quests/bountiesgdx3/bq_av02.qst", 2507287552u, { 0, 1, 2 }); const auto inner = gate("Necropolis Interior Rift");
        g = nav::Plan(index, inner.area, inner.pos, bastion, none);
        Check(g.size() == 1 && g[0].via == "Chthonic Rift" && nav::FlatDistance(g[0].next, { -5457.9f, 0, -1663.9f }) < 3 && g[0].Walkable(), "the Bastion of Chaos through its rift in the Necropolis");
        const auto best = nav::BestRift(index, nav::Places(index, bastion, "quests/bountiesgdx3/bq_av02.qst", 2507287552u, none), any);
        Check(best.rift && best.rift->name == inner.name, "and by the riftgate next to it");
        // The burrow in Homestead opens at one of eight holes. Seen shut, the next one is tried; going through one settles it.
        const int burrow = index.AreaOf("Levels/Undergrounds_C/RegionUG_DermapteranBurrow_A01.lvl"); std::vector<int> holes; int out = -1;
        for (int k = 0; k < int(index.doors.size()); ++k) if (index.doors[k].random && index.doors[k].toArea == burrow) holes.push_back(k); else if (index.doors[k].fromArea == burrow && index.doors[k].toArea == dc) out = k;
        Check(holes.size() == 8 && out >= 0 && index.doors[holes[0]].label == "Cave Entrance (one of 8 spots)", "the burrow in Homestead has eight holes");
        const nav::Target inside{ burrow, index.doors[holes[0]].to, "hunt", "queen", {}, {}, 0 }; auto& o = index.openings; const auto home = gate("Homestead Rift"); uint64_t time = 1000;
        auto to = [&](const nav::Vec3& from) { index.hereNode = -1; const auto goal = nav::Reach(index, dc, from).To(inside, "x", 1); int k = 0; while (k < 8 && nav::FlatDistance(goal.next, index.doors[holes[size_t(k)]].from) > .1f) ++k; return k; };
        const int first = to(home.pos); Check(first < 8, "it leads to one of them");
        auto stand = [&](int area, const nav::Vec3& pos, int seconds) { for (int i = 0; i < seconds; ++i) o.Update(index.doors, area, pos, time += 1000); };
        std::set<int> tried{ first }; nav::Vec3 pos = home.pos; stand(dc, pos, 2);
        for (int i = 0, k = first; i < 7; ++i) { pos = index.doors[holes[size_t(k)]].from; stand(dc, pos, 12); k = to(pos); tried.insert(k); }
        Check(tried.size() == 8 && !tried.count(8), "each hole that is shut leads on to another one");
        o.Reset(); pos = index.doors[holes[3]].from; stand(dc, pos, 2); stand(burrow, inside.pos, 20); stand(dc, pos, 20);
        Check(o.open.count(holes[3]) && o.shut.size() == 7 && to(home.pos) == 3, "going through one: it is that one, also after coming out");
        o.Reset(); stand(dc, pos, 2); stand(inner.area, inner.pos, 5); Check(o.shut.empty() && o.open.empty(), "away by riftgate from beside one says nothing");
        o.Reset(); Check(to(home.pos) == first, "a new session starts over");
    }
    nav::Quests all;
    for (const auto& [quest, tasks] : index.quests) for (const auto& [task, step] : tasks) if (task) { all[quest].tracked = true; auto& open = all[quest].tasks[task]; for (const auto& [o, _] : step.targets) open.insert(o); }
    auto t0 = std::chrono::steady_clock::now(); g = nav::Plan(index, dc, crossing, all, none);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    for (int i = 0; i < 20; ++i) nav::BestRift(index, boss, any);
    const double each = (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() - ms) / 20;
    printf("     riftgate search %.2f ms\n", each); Check(each < 5, "riftgate search is fast enough");
    printf("     %zu goals from every quest at once in %.2f ms\n", g.size(), ms); Check(ms < 15, "planning is fast enough for the game thread");
    {
        // Achievement mode: from Devil's Crossing with every riftgate open, each one still missing has a mark and a way there.
        const std::set<std::string> tokens{ "AREAF_RETAKEINDUSTRIALDISTRICT" };
        const nav::HasToken has = [&](const std::string& t) { return tokens.count(t) != 0; };
        nav::Quests real; real["quests/some.qst"] = { true, { { 5, { 0 } } } };
        const auto locked = [](const std::string&) { return false; }; const auto all = [](const std::string&) { return true; };
        const auto hunted = nav::Hunt(index.achievements, real, locked, true);
        Check(index.achievements.size() == 29 && hunted.size() == 16 && !hunted.at("quests/some.qst").tracked, "achievements: tracked quests make way, one giant entry per difficulty");
        Check(hunted.count("achievements/ach313") && !hunted.count("achievements/ach312") && nav::Hunt(index.achievements, real, locked, false).count("achievements/ach312"), "achievements: the Ultimate one only on Ultimate");
        Check(nav::Hunt(index.achievements, real, all, true).size() == 1, "achievements: unlocked ones are gone");
        const auto one = nav::Hunt(index.achievements, real, [](const std::string& id) { return id != "ACH081"; }, true);
        Check(one.size() == 2 && one.count("achievements/ach081"), "achievements: only the missing one is left");
        bool places = true, gates = true;
        for (const auto& a : index.achievements)
        {
            const auto q = nav::Hunt(index.achievements, real, [&](const std::string& id) { return id != a.id; }, a.on == "ultimate", a.ascendant);
            const auto found = nav::Places(index, q, a.quest, 1, has);
            if (found.empty()) { places = false; printf("no place: %s\n", a.name.c_str()); continue; }
            const auto rift = nav::BestRift(index, found, all);
            printf("%s: %s, %zu places, riftgate %s %.0f m\n", a.name.c_str(), found[0]->label.c_str(), found.size(), rift.rift ? rift.rift->name.c_str() : "none", rift.cost);
            if (!rift.rift) gates = false;
        }
        const auto high = nav::Hunt(index.achievements, real, locked, true, true);
        Check(high.size() == 13 && high.count("achievements/ach324") && !high.count("achievements/ach317") && !hunted.count("achievements/ach324"), "achievements: the Ascendant ones are a list of their own");
        Check(nav::Places(index, high, "achievements/ach338", 1, has).size() == 9, "achievements: any boss will do leads to all nine");
        const auto chests = nav::Hunt(index.achievements, real, [](const std::string& id) { return id != "ACH333"; }, true);
        const auto before = nav::Places(index, chests, "achievements/ach333", 1, has); std::set<std::string> held{ before.at(0)->forbid.at(0) };
        const auto after = nav::Places(index, chests, "achievements/ach333", 1, [&](const std::string& t) { return held.count(t) != 0; });
        Check(!after.empty() && after.size() < before.size(), "achievements: an opened chest is not marked again");
        bool marked = true; for (const auto& t : index.targets) if (t.kind == "quest" && !t.forbid.empty() && t.forbid[0].starts_with("lore:")) marked &= t.forbid[0].ends_with(".dbr");
        Check(marked, "achievements: notes carry their record");
        auto start = std::chrono::steady_clock::now(); nav::Plan(index, dc, crossing, hunted, has);
        for (const auto& [q, _] : hunted) nav::BestRift(index, nav::Places(index, hunted, q, 1, has), all);
        const double took = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(); printf("achievements: planned in %.2f ms\n", took); Check(took < 60, "achievements: planning is fast enough");
        Check(places, "achievements: every one has a place to go"); Check(gates, "achievements: a riftgate leads to every one");
    }
    return failures != 0;
}
