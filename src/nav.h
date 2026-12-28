// Quest index, door routing and target selection. No game or Windows dependencies.
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <istream>
#include <limits>
#include <map>
#include <queue>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace nav
{
    struct Vec3 { float x = 0, y = 0, z = 0; };
    inline float FlatDistance(const Vec3& a, const Vec3& b) { return std::hypot(a.x - b.x, a.z - b.z); }

    struct Level { int area = -1; std::string name; };
    struct Door { int fromArea, toArea; Vec3 from, to; std::string label; int slot = 0; bool random = false; }; // random: the game opens only one of several, picked when a character is loaded
    struct Target { int area; Vec3 pos; std::string kind, label; std::vector<std::string> need, forbid; int slot = 0; };

    // What the index knows about one quest step. Objectives are numbered by position; task 0 holds whoever starts the quest.
    struct Follow { std::string quest, token; };
    struct Step { std::map<int, std::vector<int>> targets; std::map<int, std::vector<Follow>> follow; std::set<int> talk; std::map<int, std::vector<int>> waits; };

    struct Rift { std::string uid; int area; Vec3 pos; float mapX, mapY; std::string name; };
    struct MapSection { std::string texture; float x, y; };

    inline std::string Normalize(std::string s)
    {
        for (auto& c : s) { if (c == '\\') c = '/'; else if (c >= 'A' && c <= 'Z') c += 32; }
        while (!s.empty() && s[0] == '/') s.erase(0, 1);
        return s;
    }
    inline std::vector<std::string> Split(const std::string& s, char sep)
    {
        std::vector<std::string> out; size_t p = 0;
        for (;;) { auto e = s.find(sep, p); out.push_back(s.substr(p, e == s.npos ? e : e - p)); if (e == s.npos) return out; p = e + 1; }
    }

    // Conditions are story tokens, or "item:<record>*<count>" for something the player has to hold.
    inline bool ItemNeeded(const std::string& condition, std::string& record, int& count)
    {
        if (!condition.starts_with("item:")) return false;
        const auto star = condition.find('*');
        record = condition.substr(5, star == condition.npos ? star : star - 5);
        count = star == condition.npos ? 1 : std::max(1, std::atoi(condition.c_str() + star + 1));
        return true;
    }

    // The walkable ground in 8 m blocks, made from the game's navigation data by tools/walkmap.cpp.
    struct WalkNode { Vec3 pos; int32_t blockX, blockZ, piece; uint32_t mask, first; };
    struct Walk
    {
        std::vector<WalkNode> nodes; std::vector<uint32_t> edges;
        std::vector<std::pair<int, int>> pieces;              // node range of each connected piece of ground
        std::unordered_map<int64_t, std::vector<int>> blocks;
        static int64_t Key(int x, int z) { return (int64_t(x) << 32) ^ uint32_t(z); }

        bool Load(std::istream& in)
        {
            static_assert(sizeof(WalkNode) == 32);
            *this = {};
            uint32_t head[4]{};
            if (!in.read(reinterpret_cast<char*>(head), sizeof head) || head[0] != 0x4B4C4157 || head[1] != 1 || head[2] > 5000000 || head[3] > 50000000) return false;
            nodes.resize(head[2]); edges.resize(head[3]);
            bool ok = in.read(reinterpret_cast<char*>(nodes.data()), std::streamsize(nodes.size() * sizeof(WalkNode)))
                && in.read(reinterpret_cast<char*>(edges.data()), std::streamsize(edges.size() * 4));
            for (int i = 0; ok && i < int(nodes.size()); ++i)
            {
                const auto& n = nodes[i];
                if (n.piece == int(pieces.size())) pieces.push_back({ i, i });
                ok = n.piece == int(pieces.size()) - 1 && n.first <= edges.size() && (!i || n.first >= nodes[i - 1].first);
                if (ok) { pieces.back().second = i + 1; blocks[Key(n.blockX, n.blockZ)].push_back(i); }
            }
            for (int i = 0; ok && i < int(nodes.size()); ++i)
                for (uint32_t e = nodes[i].first; ok && e < End(i); ++e) ok = edges[e] < nodes.size() && nodes[edges[e]].piece == nodes[i].piece;
            if (!ok) *this = {};
            return ok;
        }
        uint32_t End(int node) const { return node + 1 < int(nodes.size()) ? nodes[node + 1].first : uint32_t(edges.size()); }

        // The ground at or next to a position; -1 when there is none within reach.
        int Nearest(const Vec3& p) const
        {
            const int bx = int(std::floor(p.x / 8)), bz = int(std::floor(p.z / 8)); int best = -1; float distance = 10;
            for (int z = bz - 1; z <= bz + 1; ++z) for (int x = bx - 1; x <= bx + 1; ++x)
            {
                const auto it = blocks.find(Key(x, z)); if (it == blocks.end()) continue;
                for (int n : it->second)
                {
                    const float height = 3 * std::max(0.f, std::fabs(nodes[n].pos.y - p.y) - 3); if (height >= distance) continue;
                    for (int k = 0; k < 16; ++k)
                    {
                        if (!(nodes[n].mask >> k & 1)) continue;
                        const float cx = x * 8 + k % 4 * 2 + 1.f, cz = z * 8 + k / 4 * 2 + 1.f;
                        const float d = height + std::hypot(std::max(0.f, std::fabs(p.x - cx) - 1), std::max(0.f, std::fabs(p.z - cz) - 1));
                        if (d < distance) { distance = d; best = n; }
                    }
                }
            }
            return best;
        }
        // Walking distance from a node to every node of its piece.
        std::vector<float> Field(int start) const
        {
            const auto [begin, end] = pieces[nodes[start].piece];
            std::vector<float> cost(size_t(end - begin), std::numeric_limits<float>::infinity());
            using Item = std::pair<float, int>;
            std::priority_queue<Item, std::vector<Item>, std::greater<>> open;
            cost[start - begin] = 0; open.push({ 0, start });
            while (!open.empty())
            {
                const auto [c, a] = open.top(); open.pop();
                if (c > cost[a - begin]) continue;
                for (uint32_t e = nodes[a].first; e < End(a); ++e)
                    if (const int b = int(edges[e]); c + FlatDistance(nodes[a].pos, nodes[b].pos) < cost[b - begin])
                    { cost[b - begin] = c + FlatDistance(nodes[a].pos, nodes[b].pos); open.push({ cost[b - begin], b }); }
            }
            return cost;
        }
    };

    // Places looked at while their step stayed open, so a hunt with several places moves on to the next one.
    struct Visits
    {
        static constexpr float kNear = 15, kLeft = 30;              // metres
        static constexpr uint64_t kStay = 12000, kForget = 900000;  // milliseconds; after a while it may have respawned
        struct Spot { int area; Vec3 pos; uint64_t time; };
        std::vector<Spot> done, close;

        static const Spot* Find(const std::vector<Spot>& list, int area, const Vec3& pos)
        { for (const auto& s : list) if (s.area == area && FlatDistance(s.pos, pos) < kNear) return &s; return nullptr; }
        uint64_t When(int area, const Vec3& pos) const { const auto* s = Find(done, area, pos); return s ? s->time : 0; }
        // Call regularly with the places now pointed at. Seen means: stayed close for a while, or was close and left.
        void Update(int area, const Vec3& player, const std::vector<Vec3>& goals, uint64_t now)
        {
            std::erase_if(done, [&](const Spot& s) { return now - s.time > kForget; });
            for (const auto& g : goals) if (FlatDistance(player, g) < kNear && !Find(close, area, g)) close.push_back({ area, g, now });
            std::erase_if(close, [&](const Spot& s) {
                if (s.area == area && FlatDistance(player, s.pos) <= kLeft && now - s.time < kStay) return false;
                std::erase_if(done, [&](const Spot& d) { return d.area == s.area && FlatDistance(d.pos, s.pos) < kNear; });
                done.push_back({ s.area, s.pos, now }); return true; });
        }
    };

    // Caves and rifts that open at one of several spots: which ones turned out shut, and which one is open, until the next load-in.
    struct Openings
    {
        static constexpr float kNear = 15, kLeft = 30, kArrived = 25; // metres
        static constexpr uint64_t kStay = 8000;                       // milliseconds
        std::set<int> shut, open; std::map<int, uint64_t> close; int area = -1; Vec3 last;

        void Reset() { *this = {}; }
        void Found(const std::vector<Door>& doors, int door)
        {
            const auto& d = doors[size_t(door)]; open.insert(door); shut.erase(door);
            for (int k = 0; k < int(doors.size()); ++k) if (k != door && doors[size_t(k)].random && doors[size_t(k)].fromArea == d.fromArea && doors[size_t(k)].toArea == d.toArea) { shut.insert(k); open.erase(k); }
        }
        // Call regularly. Going through one shows that it is open; standing at one, or leaving it, without going through that it is not.
        void Update(const std::vector<Door>& doors, int now, const Vec3& player, uint64_t time)
        {
            if (now < 0) return;
            const bool moved = area >= 0 && now != area;
            for (int k = 0; k < int(doors.size()); ++k)
            {
                const auto& d = doors[size_t(k)]; if (!d.random) continue;
                if (moved && ((d.fromArea == area && d.toArea == now && FlatDistance(d.from, last) < kArrived) || (d.fromArea == now && d.toArea == area && FlatDistance(d.from, player) < kArrived))) Found(doors, k);
                if (!open.count(k) && !shut.count(k) && d.fromArea == now && FlatDistance(d.from, player) < kNear) close.try_emplace(k, time);
            }
            std::erase_if(close, [&](const auto& c) {
                const auto& d = doors[size_t(c.first)];
                if (open.count(c.first) || d.fromArea != now) return true; // through it, or away by riftgate: nothing learned
                if (FlatDistance(d.from, player) <= kLeft && time - c.second < kStay) return false;
                shut.insert(c.first); return true; });
            area = now; last = player;
        }
    };

    // An achievement to lead to, as a quest of its own. on: "ultimate", "lower" or empty for any difficulty; count: tokens that show progress.
    // ascendant: in the second list; anywhere: counts without Ascendant mode being on.
    struct Achievement { std::string quest, id, name, hint, on; std::vector<std::string> count; bool ascendant = false, anywhere = false; };

    struct Index
    {
        Visits visits; Openings openings;
        // Distances from one spot to every door out of its area and every target in it, in the order of those lists.
        struct Row { std::vector<float> doors, targets; };
        Walk walk;
        std::unordered_map<int, std::vector<int>> targetsIn;
        std::vector<Row> fromDoor, fromRift;                  // from where each door leads to, and from each riftgate
        std::vector<int> doorNode, targetNode;                // ground at each door's near side and at each target

        // Ground that does not hang together is behind a gate, a boat or a jump: possible, but a last resort.
        static constexpr float kDetour = 1.5f, kGap = 300;
        Row MakeRow(int area, const Vec3& pos, int node, const std::vector<float>& field) const
        {
            auto distance = [&](const Vec3& to, int other) {
                const float line = FlatDistance(pos, to);
                if (node < 0 || other < 0) return line;
                const auto& a = walk.nodes[node]; const auto& b = walk.nodes[other];
                return a.piece == b.piece ? std::max(line, field[other - walk.pieces[a.piece].first]) : line * kDetour + kGap; };
            Row row;
            if (const auto it = doorsFrom.find(area); it != doorsFrom.end()) for (int k : it->second) row.doors.push_back(distance(doors[k].from, doorNode[k]));
            if (const auto it = targetsIn.find(area); it != targetsIn.end()) for (int k : it->second) row.targets.push_back(distance(targets[k].pos, targetNode[k]));
            return row;
        }
        Row MakeRow(int area, const Vec3& pos) const
        { const int node = walk.Nearest(pos); return MakeRow(area, pos, node, node < 0 ? std::vector<float>{} : walk.Field(node)); }
        // The player's own row; the ground search only runs again once they reach another block. Not thread safe.
        const Row& Here(int area, const Vec3& pos) const
        {
            if (const int node = walk.Nearest(pos); node != hereNode) { hereNode = node; hereField = node < 0 ? std::vector<float>{} : walk.Field(node); }
            return hereRow = MakeRow(area, pos, hereNode, hereField);
        }
        mutable int hereNode = -1; mutable std::vector<float> hereField; mutable Row hereRow;
        void Measure()
        {
            hereNode = -1; hereField.clear();
            targetsIn.clear(); fromDoor.clear(); fromRift.clear(); doorNode.clear(); targetNode.clear();
            for (auto& [_, list] : doorsFrom) for (size_t i = 0; i < list.size(); ++i) doors[list[i]].slot = int(i);
            for (size_t i = 0; i < targets.size(); ++i) { auto& list = targetsIn[targets[i].area]; targets[i].slot = int(list.size()); list.push_back(int(i)); }
            for (const auto& d : doors) doorNode.push_back(walk.Nearest(d.from));
            for (const auto& t : targets) targetNode.push_back(walk.Nearest(t.pos));
            for (const auto& d : doors) fromDoor.push_back(MakeRow(d.toArea, d.to));
            for (const auto& r : rifts) fromRift.push_back(MakeRow(r.area, r.pos));
        }
        // Extra places to lead to, such as the start of a farm route, after the ones from the index file. Not thread safe.
        size_t ownTargets = 0;
        int AddPlace(int area, const Vec3& pos, const std::string& label)
        {
            if (!ownTargets) ownTargets = targets.size();
            const int node = walk.Nearest(pos); const auto field = node < 0 ? std::vector<float>{} : walk.Field(node);
            auto distance = [&](const Vec3& from) {
                const float line = FlatDistance(from, pos); const int other = walk.Nearest(from);
                if (node < 0 || other < 0) return line;
                const auto& a = walk.nodes[node]; const auto& b = walk.nodes[other];
                return a.piece == b.piece ? std::max(line, field[other - walk.pieces[a.piece].first]) : line * kDetour + kGap; };
            auto& list = targetsIn[area]; const int slot = int(list.size());
            list.push_back(int(targets.size())); targets.push_back({ area, pos, "route", label, {}, {}, slot }); targetNode.push_back(node);
            if (const auto it = doorsInto.find(area); it != doorsInto.end()) for (int k : it->second) fromDoor[k].targets.push_back(distance(doors[k].to));
            for (size_t i = 0; i < rifts.size(); ++i) if (rifts[i].area == area) fromRift[i].targets.push_back(distance(rifts[i].pos));
            return int(targets.size()) - 1;
        }
        void RemovePlaces()
        {
            if (!ownTargets) return;
            for (size_t i = targets.size(); i-- > ownTargets;)
            {
                const int area = targets[i].area; targetsIn[area].pop_back();
                if (const auto it = doorsInto.find(area); it != doorsInto.end()) for (int k : it->second) fromDoor[k].targets.pop_back();
                for (size_t n = 0; n < rifts.size(); ++n) if (rifts[n].area == area) fromRift[n].targets.pop_back();
            }
            targets.erase(targets.begin() + long(ownTargets), targets.end()); targetNode.resize(ownTargets);
        }
        // Without this the index still works, with straight-line distances.
        bool LoadWalk(std::istream& in) { const bool ok = walk.Load(in); Measure(); return ok; }

        std::vector<Level> levels;
        std::vector<Door> doors;
        std::vector<Target> targets;
        std::unordered_map<std::string, int> levelByName;
        std::unordered_map<int, std::vector<int>> doorsFrom, doorsInto;
        std::map<std::string, std::map<uint32_t, Step>> quests;
        std::vector<Rift> rifts;
        std::vector<MapSection> sections;
        std::vector<Achievement> achievements;

        bool Load(std::istream& in)
        {
            std::string line; bool header = false, complete = false;
            auto vec = [](const std::vector<std::string>& f, size_t i) {
                return Vec3{ std::strtof(f[i].c_str(), nullptr), std::strtof(f[i + 1].c_str(), nullptr), std::strtof(f[i + 2].c_str(), nullptr) }; };
            auto area = [&](const std::string& s) { const auto i = std::strtoul(s.c_str(), nullptr, 10); return i < levels.size() ? levels[i].area : -1; };
            auto step = [&](const std::vector<std::string>& f) -> Step& { return quests[f[1]][uint32_t(std::strtoul(f[2].c_str(), nullptr, 10))]; };
            auto list = [](const std::string& s) { return s.empty() ? std::vector<std::string>{} : Split(s, ','); };
            while (std::getline(in, line))
            {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                const auto f = Split(line, '\t');
                if (f[0] == "QROUTE") header = f.size() > 1 && f[1] == "6";
                else if (f[0] == "L" && f.size() == 7) { levels.push_back({ std::atoi(f[5].c_str()), f[6] }); levelByName[f[6]] = int(levels.size()) - 1; }
                else if (f[0] == "D" && f.size() == 10) { doorsFrom[area(f[1])].push_back(int(doors.size())); doorsInto[area(f[5])].push_back(int(doors.size())); doors.push_back({ area(f[1]), area(f[5]), vec(f, 2), vec(f, 6), f[9], 0, f[9].ends_with(" spots)") }); }
                else if (f[0] == "T" && f.size() == 12)
                {
                    step(f).targets[std::atoi(f[3].c_str())].push_back(int(targets.size()));
                    targets.push_back({ area(f[4]), vec(f, 5), f[8], f[9], list(f[10]), list(f[11]) });
                }
                else if (f[0] == "G" && f.size() == 6) step(f).follow[std::atoi(f[3].c_str())].push_back({ f[4], f[5] });
                else if (f[0] == "K" && f.size() == 4) step(f).talk.insert(std::atoi(f[3].c_str()));
                else if (f[0] == "W" && f.size() == 5) step(f).waits[std::atoi(f[3].c_str())].push_back(std::atoi(f[4].c_str()));
                else if (f[0] == "R" && f.size() == 9) rifts.push_back({ f[1], area(f[2]), vec(f, 3), std::strtof(f[6].c_str(), nullptr), std::strtof(f[7].c_str(), nullptr), f[8] });
                else if (f[0] == "M" && f.size() == 4) sections.push_back({ f[1], std::strtof(f[2].c_str(), nullptr), std::strtof(f[3].c_str(), nullptr) });
                else if (f[0] == "A" && f.size() == 9) achievements.push_back({ f[1], f[2], f[3], f[4], f[5], list(f[6]), f[7] == "ascendant", f[8] == "1" });
                else if (f[0] == "END") complete = true;
                else return false;
            }
            if (!header || !complete || levels.empty()) return false;
            Measure();
            return true;
        }
        // The game may report a level with or without a leading directory.
        int AreaOf(const std::string& levelPath) const
        {
            const auto name = Normalize(levelPath);
            if (auto it = levelByName.find(name); it != levelByName.end()) return levels[it->second].area;
            if (name.empty()) return -1;
            for (const auto& l : levels)
                if ((l.name.size() > name.size() && l.name.ends_with("/" + name)) || (name.size() > l.name.size() && name.ends_with("/" + l.name))) return l.area;
            return -1;
        }
    };

    // Quests in progress: for each active task, the positions of the objectives still to be done.
    struct Quest { bool tracked = false; std::map<uint32_t, std::set<int>> tasks; };
    using Quests = std::map<std::string, Quest>;
    using HasToken = std::function<bool(const std::string&)>;

    // Achievement mode: the ones not unlocked take the place of the tracked quests. The real quests stay, since one may be waiting for them.
    inline Quests Hunt(const std::vector<Achievement>& all, Quests quests, const std::function<bool(const std::string&)>& unlocked, bool ultimate, bool ascendant = false)
    {
        for (auto& [_, q] : quests) q.tracked = false;
        for (const auto& a : all) if (a.ascendant == ascendant && !unlocked(a.id) && (a.on.empty() || (a.on == "ultimate") == ultimate)) quests[a.quest] = { true, { { 1, { 0 } } } };
        return quests;
    }

    struct Goal
    {
        std::string quest, label, via;   // via: door to take next, empty when the target is in this area
        uint32_t task = 0;
        std::string kind;
        Vec3 next, final;
        float cost = 0;                  // estimated walking distance, infinite when only a riftgate gets there
        bool Walkable() const { return std::isfinite(cost); }
    };

    inline bool SameQuest(const std::string& a, const std::string& b)
    { return a == b || a.ends_with("/" + b) || b.ends_with("/" + a); }

    constexpr float kDoorCost = 15, kShortcutCost = 300; // links inside one area are often locked shortcuts or boats
    constexpr float kShutCost = 5000; // a spot seen shut: only when nothing else is left
    inline float Penalty(const Index& index, int door)
    { const auto& d = index.doors[size_t(door)]; return kDoorCost + (d.fromArea == d.toArea ? kShortcutCost : 0) + (index.openings.shut.count(door) ? kShutCost : 0); }
    inline bool Available(const Target& t, const HasToken& hasToken)
    { return std::all_of(t.need.begin(), t.need.end(), hasToken) && std::none_of(t.forbid.begin(), t.forbid.end(), hasToken); }

    // Where a quest step can be worked on now. The closing talk with an NPC only counts once everything else is done,
    // and a step that waits for another quest leads to that quest's places, or to whoever starts it.
    inline std::vector<const Target*> Places(const Index& index, const Quests& quests, const std::string& quest, uint32_t task, const HasToken& hasToken, int depth = 0)
    {
        std::vector<const Target*> out;
        const auto state = std::find_if(quests.begin(), quests.end(), [&](const auto& q) { return SameQuest(q.first, quest); });
        auto known = index.quests.find(quest);
        if (known == index.quests.end()) known = std::find_if(index.quests.begin(), index.quests.end(), [&](const auto& q) { return SameQuest(q.first, quest); });
        if (state == quests.end() || known == index.quests.end()) return out;
        const auto active = state->second.tasks.find(task); const auto found = known->second.find(task);
        if (active == state->second.tasks.end() || found == known->second.end()) return out;
        const Step& step = found->second;
        auto add = [&](const Step& s, int objective) {
            const auto it = s.targets.find(objective); if (it == s.targets.end()) return false;
            // Of several places, only those not visited yet; once all were, the one seen longest ago. People and hunting grounds stay put.
            auto seen = [&](const Target* t) { return t->kind == "talk" || t->kind == "area" ? 0 : index.visits.When(t->area, t->pos); };
            std::vector<const Target*> open; uint64_t oldest = std::numeric_limits<uint64_t>::max();
            for (int i : it->second)
                if (const auto* t = &index.targets[i]; Available(*t, hasToken)) { open.push_back(t); oldest = std::min(oldest, seen(t)); }
            for (const auto* t : open) if (seen(t) == oldest && std::find(out.begin(), out.end(), t) == out.end()) out.push_back(t);
            return !open.empty(); };
        // Bring the item first: a place that uses it waits while the item is missing, if we know where to get it.
        auto waiting = [&](int objective) {
            const auto it = step.waits.find(objective);
            return it != step.waits.end() && std::any_of(it->second.begin(), it->second.end(), [&](int item) {
                const auto places = step.targets.find(item);
                return active->second.count(item) && places != step.targets.end()
                    && std::any_of(places->second.begin(), places->second.end(), [&](int i) { return Available(index.targets[i], hasToken); }); }); };
        bool work = false;
        for (int objective : active->second)
        {
            if (step.talk.count(objective)) continue;
            work = true;
            if (waiting(objective)) continue;
            bool own = true; // use this step's own places, unless other quests lead the way or everything it waited for is in hand
            if (const auto it = step.follow.find(objective); it != step.follow.end() && depth < 3)
            {
                bool pending = false, led = false;
                for (const auto& f : it->second)
                {
                    if (!f.token.empty() && hasToken(f.token)) continue;
                    pending = true;
                    const auto other = std::find_if(quests.begin(), quests.end(), [&](const auto& q) { return SameQuest(q.first, f.quest); });
                    if (other != quests.end())
                    {
                        for (const auto& [id, _] : other->second.tasks)
                            for (const auto* t : Places(index, quests, f.quest, id, hasToken, depth + 1))
                            {
                                led = true;
                                if (std::find(out.begin(), out.end(), t) == out.end()) out.push_back(t);
                            }
                    }
                    else if (const auto q = index.quests.find(f.quest); q != index.quests.end())
                        if (const auto start = q->second.find(0); start != q->second.end()) led |= add(start->second, 0);
                }
                own = pending && !led;
            }
            if (own) add(step, objective);
        }
        if (!work) for (int objective : step.talk) add(step, objective);
        return out;
    }

    struct RiftChoice { const Rift* rift = nullptr; float cost = std::numeric_limits<float>::infinity(); };

    // The unlocked riftgate with the shortest walk to any of these places.
    inline RiftChoice BestRift(const Index& index, const std::vector<const Target*>& targets, const std::function<bool(const std::string&)>& unlocked)
    {
        const float inf = std::numeric_limits<float>::infinity();
        std::vector<float> cost(index.doors.size(), inf); // from the near side of each door to the objective
        using Item = std::pair<float, int>;
        std::priority_queue<Item, std::vector<Item>, std::greater<>> open;
        auto relax = [&](int area, bool door, int slot, float base) {
            if (const auto it = index.doorsInto.find(area); it != index.doorsInto.end())
                for (int k : it->second)
                {
                    const auto& row = index.fromDoor[k];
                    if (const float c = base + (door ? row.doors : row.targets)[slot] + Penalty(index, k); c < cost[k]) { cost[k] = c; open.push({ c, k }); }
                } };
        for (const auto* t : targets) relax(t->area, false, t->slot, 0);
        while (!open.empty())
        {
            const auto [c, k] = open.top(); open.pop();
            if (c <= cost[k]) relax(index.doors[k].fromArea, true, index.doors[k].slot, c);
        }
        RiftChoice best;
        for (size_t i = 0; i < index.rifts.size(); ++i)
        {
            const auto& r = index.rifts[i]; const auto& row = index.fromRift[i];
            if (!unlocked(r.uid)) continue;
            float c = inf;
            for (const auto* t : targets) if (t->area == r.area) c = std::min(c, row.targets[t->slot]);
            if (const auto it = index.doorsFrom.find(r.area); it != index.doorsFrom.end())
                for (int k : it->second) c = std::min(c, row.doors[index.doors[k].slot] + cost[k]);
            if (c < best.cost) best = { &r, c };
        }
        return best;
    }

    // The walk from the player to every door, and from there to any target.
    struct Reach
    {
      const Index& index; int area; const Index::Row& here;
      std::vector<float> cost; std::vector<int> first; std::unordered_map<int, std::vector<int>> arrivals;
      Reach(const Index& i, int a, const Vec3& player) : index(i), area(a), here(i.Here(a, player))
      {
        const float inf = std::numeric_limits<float>::infinity();
        cost.assign(index.doors.size(), inf); first.assign(index.doors.size(), -1);
        using Item = std::pair<float, int>;
        std::priority_queue<Item, std::vector<Item>, std::greater<>> open;
        auto relax = [&](int from, const Index::Row& row, float base, int via) {
            const auto it = index.doorsFrom.find(from);
            if (it == index.doorsFrom.end()) return;
            for (int k : it->second)
            {
                const auto& d = index.doors[k];
                const float c = base + row.doors[d.slot] + Penalty(index, k);
                if (c < cost[k]) { cost[k] = c; first[k] = via < 0 ? k : via; open.push({ c, k }); }
            } };
        relax(area, here, 0, -1);
        while (!open.empty())
        {
            const auto [c, k] = open.top(); open.pop();
            if (c > cost[k]) continue;
            arrivals[index.doors[k].toArea].push_back(k);
            relax(index.doors[k].toArea, index.fromDoor[k], c, first[k]);
        }
      }
      Goal To(const Target& t, const std::string& quest, uint32_t task) const
      {
        Goal g{ quest, t.label, "", task, t.kind, t.pos, t.pos, t.area == area ? here.targets[t.slot] : std::numeric_limits<float>::infinity() };
        if (const auto it = arrivals.find(t.area); it != arrivals.end())
            for (int k : it->second)
            {
                const float c = cost[k] + index.fromDoor[k].targets[t.slot];
                if (c < g.cost) { g.cost = c; g.next = index.doors[first[k]].from; g.via = index.doors[first[k]].label; }
            }
        return g;
      }
    };

    inline std::vector<Goal> Plan(const Index& index, int area, const Vec3& player, const Quests& quests, const HasToken& hasToken)
    {
        std::vector<Goal> goals;
        if (area < 0 || quests.empty()) return goals;
        const Reach reach(index, area, player);
        for (const auto& [quest, state] : quests)
        {
            if (!state.tracked) continue;
            for (const auto& [task, _] : state.tasks)
            {
                Goal best;
                for (const auto* t : Places(index, quests, quest, task, hasToken))
                {
                    const Goal g = reach.To(*t, quest, task);
                    if (best.quest.empty() || g.cost < best.cost) best = g;
                }
                if (!best.quest.empty()) goals.push_back(best);
            }
        }
        std::sort(goals.begin(), goals.end(), [](const Goal& a, const Goal& b) { return a.cost < b.cost; });
        return goals;
    }

    // Follow the nearest goal without flickering between similar ones. Step() moves to another goal and stays there until the
    // player comes close to a different one; Lock() keeps the goal, and then that quest's next steps, until it is unlocked.
    struct Selection
    {
        static constexpr float kClose = 60, kAway = 90; // metres of walking
        std::string quest; uint32_t task = 0; bool pinned = false, held = false;
        std::set<std::pair<std::string, uint32_t>> passed; // goals that were already close when stepping; they count again once left

        auto Current(const std::vector<Goal>& goals) const
        { return std::find_if(goals.begin(), goals.end(), [&](const Goal& g) { return g.quest == quest && g.task == task; }); }
        const Goal* Pick(const std::vector<Goal>& goals)
        {
            if (goals.empty()) return nullptr;
            const auto it = Current(goals);
            for (const auto& g : goals) if (g.cost > kAway) passed.erase({ g.quest, g.task });
            const Goal* pick = &goals.front();
            if (pinned)
            {
                // Finishing a step of the locked quest moves on to that quest's next step.
                const auto same = std::find_if(goals.begin(), goals.end(), [&](const Goal& g) { return g.quest == quest; });
                if (it != goals.end()) pick = &*it; else if (same != goals.end()) pick = &*same; else pinned = false;
            }
            else if (held && it != goals.end())
            {
                const auto other = std::find_if(goals.begin(), goals.end(), [&](const Goal& g) { return g.cost < kClose && !passed.count({ g.quest, g.task }); });
                if (other == goals.end() || other->cost >= it->cost) pick = &*it; else { pick = &*other; held = false; }
            }
            else
            {
                held = false;
                if (it != goals.end() && it->cost < goals.front().cost * 1.5f + 20) pick = &*it;
            }
            quest = pick->quest; task = pick->task;
            return pick;
        }
        void Step(const std::vector<Goal>& goals, int direction)
        {
            if (goals.empty()) return;
            const auto it = Current(goals); const int n = int(goals.size());
            const int at = it == goals.end() ? (direction > 0 ? -1 : 0) : int(it - goals.begin());
            const auto& g = goals[size_t((at + direction + n) % n)];
            quest = g.quest; task = g.task; pinned = false; held = true;
            passed.clear(); for (const auto& x : goals) if (x.cost <= kAway) passed.insert({ x.quest, x.task });
        }
        void Lock(const std::vector<Goal>& goals) { if (pinned) pinned = held = false; else if (Current(goals) != goals.end()) pinned = true; }
    };
}
