// Q-Route: points the way to tracked quest objectives in Grim Dawn (x64).
// Observes game state and draws on the HUD canvas; it never writes game or quest state.
// SPDX-License-Identifier: GPL-3.0-only
// Quest-state reading and compass detection are derived from GDCompanion,
// Copyright (C) 2026 BunniBranch and contributors. Modified December 2026.
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include "link.h"

namespace
{
    std::wstring g_dir;
    SRWLOCK g_logLock = SRWLOCK_INIT;
    void Log(const char* format, ...)
    {
        AcquireSRWLockExclusive(&g_logLock);
        static int lines = 0;
        if (lines < 5000)
            if (FILE* f = _wfopen((g_dir + L"qroute.log").c_str(), lines++ ? L"a" : L"w"))
            {
                SYSTEMTIME t; GetLocalTime(&t);
                fprintf(f, "%02d:%02d:%02d ", t.wHour, t.wMinute, t.wSecond);
                va_list args; va_start(args, format); vfprintf(f, format, args); va_end(args);
                fputc('\n', f); fclose(f);
            }
        ReleaseSRWLockExclusive(&g_logLock);
    }

    // MSVC x64 std::basic_string layout. The game only borrows ours by const reference.
    template<class C> struct GameString
    {
        const C* data; uint64_t pad; uint64_t size, capacity;
        explicit GameString(const std::basic_string<C>& s) : data(s.c_str()), pad(0), size(s.size()), capacity(s.size() < 32 ? 32 : s.size()) {}
    };
    template<class C> std::basic_string<C> ReadGameString(const void* object)
    {
        uint64_t size, capacity; const C* data;
        memcpy(&size, static_cast<const char*>(object) + 16, 8); memcpy(&capacity, static_cast<const char*>(object) + 24, 8);
        if (size > 512 || size > capacity) return {};
        if (capacity >= 16 / sizeof(C)) memcpy(&data, object, 8); else data = static_cast<const C*>(object);
        return data ? std::basic_string<C>(data, size) : std::basic_string<C>();
    }
    template<class T> T At(const void* object, size_t offset) { T v; memcpy(&v, static_cast<const char*>(object) + offset, sizeof v); return v; }

    struct Vec2 { float x, y; };
    struct Rect { float x, y, w, h; };
    struct Color { float r, g, b, a; };
    struct Viewport { int x, y, w, h; };
    struct WorldVec3 { void* region; nav::Vec3 pos; };

    using Ptr = void*;
    Ptr* p_gameEngine; Ptr* p_engine; Ptr* p_questRepository;
    unsigned (*ObjectId)(Ptr); Ptr (*GetMainPlayer)(Ptr); bool (*IsGameLoading)(Ptr); Ptr (*GetCamera)(Ptr);
    void (*GetCoords)(Ptr, void*); void (*GetLoadFileName)(Ptr, void*);
    const void* (*QuestFileName)(Ptr); const void* (*QuestName)(Ptr); unsigned (*NumTasks)(Ptr); Ptr (*TaskByIndex)(Ptr, int);
    unsigned (*TaskUid)(Ptr); const void* (*TaskObjectives)(Ptr); int (*ObjectiveState)(Ptr); bool (*InProgress)(Ptr, bool); bool (*IsTracked)(Ptr); bool (*PlayerHasToken)(Ptr, const void*);
    int (*ItemCount)(Ptr, const void*, const void*, const void*, void*, bool, bool, bool, bool);
    Ptr (*GetGraphics)(Ptr); int (*GraphicsWidth)(Ptr); int (*GraphicsHeight)(Ptr);
    const char* (*ResourceFileName)(const void*);
    void (*WorldProject)(Ptr, Vec2*, const WorldVec3*, const Viewport*);
    void (*TriFan)(Ptr, const void*, const Color*); void (*FillRect)(Ptr, const Rect*, const Color*);
    unsigned (*InCodex)(Ptr, const void*); Ptr (*Steam)(); bool (*SteamUnlocked)(Ptr, const void*); int (*Difficulty)(Ptr); Ptr (*GameInfo)(Ptr); unsigned (*Challenge)(Ptr);
    const Viewport* (*GetViewport)(Ptr); const void* (*TeleportIds)(Ptr);
    void (*DrawText2d)(Ptr, int, int, const void*, const void*, const Color*, int);

    void (*o_LuaUpdate)(Ptr, int);
    const void* (*o_Texture)(const void*); const void* (*o_TextureFrame)(const void*, int);
    void (*o_ShadedRect)(Ptr, const Rect*, const Rect*, const void*, const void*, const void*, const Color*, float);
    Vec2* (*o_CameraProject)(const void*, Vec2*, const nav::Vec3*, const Viewport*);
    void (*o_DetailMap)(Ptr, void*, const void*);
    void* (*o_CameraFrustum)(const void*, void*, const Viewport*);

    nav::Index g_index;
    unsigned g_canvasX, g_canvasY;
    int g_keyToggle = VK_F9, g_keyNext = VK_F10;
    bool g_showArrow = true, g_showText = true, g_showMinimap = true, g_showMap = true, g_showTrail = true, g_showMiniTrail = true;
    std::atomic<bool> g_visible{ true };
    // Interface pictures we recognise, by what they mean. Map sections follow kSection in index order.
    enum Role { kCompassLarge, kCompass, kMapFrame, kMapSwitch, kRiftIcon = kMapSwitch + 3, kSection = kRiftIcon + 3, kRoles = kSection + 32 };
    std::atomic<const void*> g_textures[kRoles];

    // Written by the game-thread tick, read by the HUD draw.
    struct Shared
    {
        std::vector<nav::Goal> goals; nav::Goal current; bool have = false, locked = false;
        nav::Rift rift; bool haveRift = false; float riftCost = 0; std::vector<nav::Rift> others, done; std::string riftFor; // others, done: gates to the rest of a run; riftFor: when the gate is for the next route of it
        std::map<std::string, std::wstring> names; ULONGLONG time = 0; int area = -1;
        bool farm = false, hunt = false, ascendant = false, along = false; std::wstring head, detail, next; // farm mode: walking along the line, which needs no star; the text above and below the route name
    };
    SRWLOCK g_lock = SRWLOCK_INIT;
    Shared g_shared;
    nav::Selection g_selection, g_huntSelection, g_ascendantSelection;
    nav::Trail g_trail; SRWLOCK g_trailLock = SRWLOCK_INIT; // written by the tick, read when the local map is drawn

    // Farm mode. Only the game thread uses these; the line of the chosen route is handed to the map drawing.
    nav::Farm g_routes;
    std::atomic<bool> g_farm{ false }, g_hunt{ false }, g_ascendant{ false }; // never farm and hunt; neither is quest mode. hunt: achievements, of the Ascendant list with g_ascendant
    std::vector<nav::TrailPoint> g_routeLine; uint64_t g_routeVersion = 0; // under g_trailLock
    app::Shared g_app;

    struct MapBasis { Vec2 x{}, z{}; ULONGLONG time = 0; };
    MapBasis g_basis;
    thread_local bool t_sampleMap = false;
    // The camera last set up for a picture the size of the local map, until the game asks what to show in it.
    thread_local Ptr t_mapRegion = nullptr;
    struct MapCamera { alignas(16) char camera[0x60]; Viewport view; ULONGLONG time = 0; };
    thread_local MapCamera t_mapCamera;

    // The map window (M): one frame picture around either the riftgate map or the local map.
    enum class MapView { None, Rifts, Local };
    struct MapWindow
    {
        Rect frame{}; ULONGLONG frameTime = 0;
        MapView view = MapView::None; ULONGLONG viewTime = 0; bool pending = false;
        Vec2 origin{}; float scale = 1;           // riftgate map: screen = origin + location * scale
        Vec2 iconShift{};                         // icon centre relative to its listed location
        std::vector<std::pair<Vec2, bool>> marks; // local map: position in the pane, is the chosen goal
        std::vector<nav::Line> trail, route;
        // Both views fill the same pane of the 1001x792 frame picture.
        Rect Pane() const { const float s = frame.w / 1001; return { frame.x + 18 * s, frame.y + 74 * s, 965 * s, 600 * s }; }
    };
    MapWindow g_map; // render thread, except the marks and lines
    SRWLOCK g_marksLock = SRWLOCK_INIT;

    bool PlayerPosition(Ptr player, WorldVec3& local, nav::Vec3& global)
    {
        alignas(16) char coords[0x80]{};
        GetCoords(player, coords);
        memcpy(&local, coords, sizeof local);
        if (!local.region) return false;
        global = { local.pos.x + At<int>(local.region, 0x3c), local.pos.y + At<int>(local.region, 0x40), local.pos.z + At<int>(local.region, 0x44) };
        return std::isfinite(global.x) && std::isfinite(global.y) && std::isfinite(global.z);
    }

    // Repository list: sentinel at +8, next at node+0, Quest2* at node+0x18.
    bool ReadQuests(nav::Quests& quests, std::map<std::string, std::wstring>& names)
    {
        const Ptr repository = p_questRepository ? *p_questRepository : nullptr;
        if (!repository) return false;
        const Ptr head = At<Ptr>(repository, 8);
        if (!head) return false;
        int guard = 0;
        for (Ptr node = At<Ptr>(head, 0); node != head; node = At<Ptr>(node, 0))
        {
            if (!node || ++guard > 4096) return false;
            const Ptr quest = At<Ptr>(node, 0x18);
            if (!quest) continue;
            const unsigned count = NumTasks(quest);
            if (count > 512) return false;
            // Quests that are not tracked matter too: a tracked one may be waiting for them.
            nav::Quest state; state.tracked = IsTracked(quest);
            for (unsigned i = 0; i < count; ++i)
            {
                const Ptr task = TaskByIndex(quest, int(i));
                if (!task || !InProgress(task, false)) continue;
                auto& open = state.tasks[TaskUid(task)];
                const void* list = TaskObjectives(task);
                const auto* begin = At<const Ptr*>(list, 0); const auto* end = At<const Ptr*>(list, 8);
                if (!begin || end < begin || end - begin > 64) continue;
                for (int k = 0; k < end - begin; ++k) if (begin[k] && ObjectiveState(begin[k]) != 1) open.insert(k); // 1: satisfied
            }
            if (state.tasks.empty()) continue;
            const auto path = nav::Normalize(ReadGameString<char>(QuestFileName(quest)));
            if (path.empty()) continue;
            if (state.tracked) names[path] = ReadGameString<wchar_t>(QuestName(quest));
            quests[path] = std::move(state);
        }
        return true;
    }

    // How many of an item the player carries or has stored, asked the way the game's own quest conditions ask.
    // Going through all bags takes a moment, so answers are kept for a while and at most one is renewed per tick.
    int CountItem(Ptr player, const std::string& record, ULONGLONG now)
    {
        struct Known { int count; ULONGLONG time; };
        static std::map<std::string, Known> known; static Ptr owner; static ULONGLONG renewed;
        if (owner != player) { known.clear(); owner = player; }
        const auto it = known.find(record);
        if (it != known.end() && (now - it->second.time < 1500 || renewed == now)) return it->second.count;
        if (it != known.end()) renewed = now;
        // The game lists the ids it finds in a vector; ours has more room than the bags have slots, so it never has to grow.
        static unsigned found[8192];
        const void* const none[3]{}; unsigned* ids[3]{ found, found, found + 8192 };
        const GameString<char> name(record);
        const int count = ItemCount(player, &name, none, none, ids, false, false, true, false);
        if (it == known.end() || it->second.count != count) Log("holding %d of %s", count, record.c_str());
        known[record] = { count, now };
        return count;
    }

    // Whether a lore note is in the codex, asked with the game's own read-only call. A few are asked per tick; until then a note
    // counts as found, so the mark does not jump to one the player has.
    bool HasNote(Ptr player, const std::string& record, ULONGLONG now)
    {
        struct Known { bool found; ULONGLONG time; };
        static std::map<std::string, Known> known; static Ptr owner; static ULONGLONG tick; static int asked;
        if (owner != player) { known.clear(); owner = player; }
        if (tick != now) { tick = now; asked = 0; }
        const auto it = known.find(record);
        if ((it != known.end() && now - it->second.time < 5000) || asked >= 25) return it == known.end() || it->second.found;
        ++asked; const GameString<char> name(record); const bool found = InCodex && InCodex(player, &name);
        if (it != known.end() && found && !it->second.found) Log("lore note found: %s", record.c_str());
        known[record] = { found, now };
        if (it == known.end() && known.size() % 25 == 0) Log("lore notes: %zu of the first %zu are in the codex", size_t(std::count_if(known.begin(), known.end(), [](const auto& k) { return k.second.found; })), known.size());
        return found;
    }

    bool OurWindow(HWND& window)
    {
        DWORD pid = 0; window = GetForegroundWindow();
        return window && GetWindowThreadProcessId(window, &pid) && pid == GetCurrentProcessId();
    }
    bool Pressed(int key, bool& held)
    {
        const bool down = key && (GetAsyncKeyState(key) & 0x8000), edge = down && !held;
        held = down; return edge;
    }

    std::wstring Wide(const std::string& s)
    {
        std::wstring out(s.size(), 0);
        out.resize(size_t(MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), out.data(), int(out.size()))));
        return out;
    }
    // Call when the chosen route changed; "all" when the routes or the run did.
    void ShowRoute(bool all)
    {
        static bool alone = false;
        auto& f = g_routes; const auto* route = f.Now();
        if (all || alone || !f.InRun(f.at))
        {
            g_index.RemovePlaces(); alone = !f.InRun(f.at);
            for (size_t i = 0; i < f.routes.size(); ++i) if (i == f.at || f.InRun(i)) f.routes[i].AddPlaces(g_index);
        }
        if (route) Log("route: %s, %zu routes in the run", route->name.c_str(), f.run.size());
        AcquireSRWLockExclusive(&g_trailLock);
        if (route) g_routeLine = route->points; else g_routeLine.clear();
        ++g_routeVersion; ReleaseSRWLockExclusive(&g_trailLock);
    }
    // What the app asked for, and routes that came, went or changed.
    void TakeRequests()
    {
        std::optional<std::vector<nav::Route>> routes; std::optional<bool> farm; std::optional<std::string> route; std::optional<std::vector<std::string>> run;
        { app::Hold h(g_app.lock); routes.swap(g_app.routes); farm.swap(g_app.farm); route.swap(g_app.route); run.swap(g_app.run); }
        static std::vector<std::string> picked; if (run) picked = *run;
        if (routes)
        {
            static bool first = true; std::string keep = g_routes.Now() ? g_routes.Now()->name : "";
            if (first)
            {
                // The route of last time, kept by the mod.
                first = false; std::ifstream in(std::filesystem::path(g_dir + L"qroute-route.txt"), std::ios::binary); std::getline(in, keep);
            }
            g_routes.SetRoutes(std::move(*routes), keep, picked); ShowRoute(true);
        }
        else if (run) { g_routes.SetRun(picked); ShowRoute(true); }
        if (route) if (const size_t i = g_routes.Named(*route); i < g_routes.routes.size()) { g_routes.Choose(i); ShowRoute(false); g_farm = true; g_hunt = false; }
        if (farm) { g_farm = *farm; g_hunt = false; }
    }
    // Steam's answer through the game's own read-only call, asked again every few seconds. Nothing here can unlock one.
    bool Unlocked(const std::string& id, ULONGLONG now)
    {
        static std::map<std::string, bool> known; static ULONGLONG asked = 0;
        const Ptr steam = Steam && SteamUnlocked ? Steam() : nullptr; if (!steam) return false;
        if (now - asked > 5000)
        {
            asked = now; size_t have = 0; const bool first = known.empty();
            for (const auto& a : g_index.achievements)
            {
                const GameString<char> s(a.id); const bool on = SteamUnlocked(steam, &s); have += on;
                if (on && !first && !known[a.id]) Log("achievement unlocked: %s", a.name.c_str());
                known[a.id] = on;
            }
            if (first) Log("achievements: %zu of %zu unlocked", have, g_index.achievements.size());
        }
        return known[id];
    }
    // Farm mode: what to walk to on the chosen route, in the form of a quest goal so it is drawn the same way.
    nav::Guide::Aim PlanRoute(Shared& state, int area, const nav::Vec3& position, const std::function<bool(const std::string&)>& unlocked)
    {
        state.farm = state.have = true; state.current.cost = std::numeric_limits<float>::infinity();
        auto& f = g_routes;
        if (!f.Now()) { state.head = L"Farm mode"; state.current.label = "No routes yet"; state.detail = L"Make one in the app"; return {}; }
        if (f.Arrive(area, position)) ShowRoute(false);
        const auto& route = *f.Now(); state.locked = f.locked; const bool run = f.InRun(f.at);
        const auto aim = f.Follow(area, position); auto& goal = state.current;
        state.head = run ? L"Farm run, " + std::to_wstring(f.DoneCount()) + L" of " + std::to_wstring(f.run.size()) + L" done"
                         : L"Farm route " + std::to_wstring(f.at + 1) + L" of " + std::to_wstring(f.routes.size());
        goal.label = route.name; goal.quest = "route";
        using D = nav::Guide::Doing;
        if (aim.doing == D::Done) { state.detail = L"Finished"; return aim; }
        state.along = aim.doing == D::Walking;
        const std::wstring left = std::to_wstring(int(aim.left)) + L" m left";
        if (aim.doing == D::Walking || aim.place < 0)
        {
            if (aim.doing == D::Walking || (area >= 0 && area == route.points.front().area)) { goal.next = goal.final = aim.pos; goal.cost = nav::FlatDistance(position, aim.pos); }
            state.detail = aim.doing == D::Walking ? left : L"No known way to the start"; return aim;
        }
        const auto& target = g_index.targets[size_t(aim.place)];
        if (area >= 0) goal = nav::Reach(g_index, area, position).To(target, "route", 0);
        const auto best = nav::BestRift(g_index, { &target }, unlocked);
        if (best.rift && best.cost + 60 < goal.cost) { state.rift = *best.rift; state.haveRift = true; state.riftCost = best.cost; }
        const std::wstring where = aim.doing == D::ToStart ? L" to the start" : L" to the next part";
        if (state.haveRift) state.detail = L"Riftgate: " + Wide(state.rift.name);
        else if (goal.Walkable()) state.detail = std::to_wstring(int(goal.cost)) + L" m" + where + (goal.via.empty() ? L"" : L", by " + Wide(goal.via));
        else state.detail = L"No known way there yet";
        return aim;
    }
    // The rest of the run: what comes next, and the gates of all of them on the riftgate map.
    void PlanRun(Shared& state, const nav::Guide::Aim& aim, const std::function<bool(const std::string&)>& unlocked)
    {
        const auto& f = g_routes; const auto* next = f.Next(); if (f.run.size() < 2) return;
        auto gate = [&](const nav::Route& r) { return r.place[0] < 0 ? nullptr : nav::BestRift(g_index, { &g_index.targets[size_t(r.place[0])] }, unlocked).rift; };
        for (size_t i : f.run)
        {
            // The one being walked counts too: its beginning is behind the player.
            const bool done = f.Done(i) || (i == f.at && f.guides[i].Walked(f.routes[i]));
            if (done || (i != f.at && &f.routes[i] != next)) if (const auto* rift = gate(f.routes[i])) (done ? state.done : state.others).push_back(*rift);
        }
        if (aim.back && !state.current.Walkable()) state.detail = L"Left this route";
        if (!next) { state.next = L"Last one, then load in again"; if (aim.back) state.haveRift = false; return; }
        const auto* rift = gate(*next); state.next = L"Next: " + Wide(next->name) + (rift ? L", " + Wide(rift->name) : L"");
        // Away from a route that was being walked, back is through the personal riftgate; any other gate is for the next one.
        if (!rift) return;
        if (f.guides[f.at].started && (!state.haveRift || aim.back)) { state.rift = *rift; state.haveRift = true; state.riftCost = 0; state.riftFor = next->name; }
        else state.others.push_back(*rift);
    }

    void Tick()
    {
        static unsigned session = 0; static bool heldToggle, heldNext; static ULONGLONG last; static std::vector<nav::Goal> goals;
        HWND window; const bool focused = OurWindow(window);
        auto with = [](int key) { return (GetAsyncKeyState(key) & 0x8000) != 0; };
        TakeRequests();
        if (Pressed(g_keyToggle, heldToggle) && focused)
        {
            if (g_hunt && with(VK_MENU)) { g_ascendant = !g_ascendant; g_visible = true; Log(g_ascendant ? "ascendant achievements" : "achievements"); }
            else if (!with(VK_SHIFT)) g_visible = !g_visible;
            else
            {
                // quests, farming, achievements, and around again
                const bool farm = !g_farm && !g_hunt, hunt = g_farm; g_farm = farm; g_hunt = hunt; g_visible = true;
                Log(farm ? "farm mode" : hunt ? "achievement mode" : "quest mode");
            }
        }
        auto& selection = !g_hunt ? g_selection : g_ascendant ? g_ascendantSelection : g_huntSelection;
        const bool next = Pressed(g_keyNext, heldNext) && focused;
        if (next && g_farm && with(VK_MENU)) { g_routes.locked = !g_routes.locked && g_routes.Now(); Log(g_routes.locked ? "route locked" : "route unlocked"); }
        else if (next && g_farm) { if (g_routes.Step(with(VK_SHIFT) ? -1 : 1)) ShowRoute(false); }
        else if (next) { if (with(VK_MENU)) selection.Lock(goals); else selection.Step(goals, with(VK_SHIFT) ? -1 : 1); }
        const auto now = GetTickCount64();
        if (!next && now - last < 300) return;
        last = now;

        Shared state;
        const Ptr engine = *p_gameEngine;
        const Ptr player = engine && !IsGameLoading(engine) ? GetMainPlayer(engine) : nullptr;
        WorldVec3 local{}; nav::Vec3 position; nav::Quests quests;
        goals.clear();
        if (player)
            // Every time a character is loaded into the world it is a new object: a new session, with a new trail.
            if (const unsigned id = ObjectId(player); id != session)
            {
                Log("new session (player %u, was %u): the trail starts over after %zu points", id, session, g_trail.points.size()); session = id;
                { app::Hold h(g_app.lock); g_app.previous = g_trail.points; g_app.newSession = true; }
                AcquireSRWLockExclusive(&g_trailLock); g_trail.Clear(); ReleaseSRWLockExclusive(&g_trailLock); g_routes.NewSession(); ShowRoute(false); g_index.openings.Reset();
            }
        if (player && PlayerPosition(player, local, position) && ReadQuests(quests, state.names))
        {
            static Ptr region; static std::string level; static int area = -1; static ULONGLONG regionTime;
            if (region != local.region || now - regionTime > 30000)
            {
                // Returned by value; the small buffer is the game's allocation and is deliberately not freed here.
                alignas(16) char name[32]{};
                GetLoadFileName(local.region, name);
                const auto path = ReadGameString<char>(name);
                const int found = g_index.AreaOf(path);
                if (region != local.region) Log("level %s area %d position %.0f %.0f %.0f", path.c_str(), found, position.x, position.y, position.z);
                region = local.region; area = found; level = path; regionTime = now;
            }
            state.area = area;
            const size_t shut = g_index.openings.shut.size(); g_index.openings.Update(g_index.doors, area, position, now);
            if (g_index.openings.shut.size() != shut) Log("random openings: %zu shut, %zu open", g_index.openings.shut.size(), g_index.openings.open.size());
            AcquireSRWLockExclusive(&g_trailLock); g_trail.Add(area, level, position, _time64(nullptr)); ReleaseSRWLockExclusive(&g_trailLock);
            if (static ULONGLONG copied; now - copied > 2000)
            {
                copied = now; app::Hold h(g_app.lock);
                if (g_app.trailVersion != g_trail.version) { g_app.trail = g_trail.points; g_app.trailVersion = g_trail.version; }
            }
            // Unlocked riftgates of this difficulty: a vector of 16-byte ids.
            auto riftgates = [&] {
                std::set<std::string> ids; const void* list = TeleportIds(player);
                const auto* begin = At<const unsigned char*>(list, 0); const auto* end = At<const unsigned char*>(list, 8);
                if (begin && end >= begin && end - begin <= 16 * 1024)
                    for (; begin + 16 <= end; begin += 16)
                    {
                        char hex[33]; for (int i = 0; i < 16; ++i) snprintf(hex + i * 2, 3, "%02x", begin[i]);
                        ids.insert(hex);
                    }
                return ids; };
            const nav::HasToken hasToken = [&](const std::string& token) {
                if (token.starts_with("lore:")) return HasNote(player, token.substr(5), now);
                std::string item; int count = 0;
                if (nav::ItemNeeded(token, item, count)) return CountItem(player, item, now) >= count;
                const GameString<char> s(token); return PlayerHasToken(player, &s); };
            if (g_hunt)
            {
                const int difficulty = Difficulty ? Difficulty(engine) : -1;
                if (static int seen = -2; seen != difficulty) { seen = difficulty; Log("difficulty %d", difficulty); }
                quests = nav::Hunt(g_index.achievements, std::move(quests), [&](const std::string& id) { return Unlocked(id, now); }, difficulty == 2, g_ascendant);
                state.names.clear(); for (const auto& a : g_index.achievements) state.names[a.quest] = Wide(a.name);
            }
            if (g_farm) { const auto ids = riftgates(); const auto open = [&](const std::string& uid) { return ids.count(uid) != 0; }; const auto aim = PlanRoute(state, area, position, open); PlanRun(state, aim, open); }
            else goals = nav::Plan(g_index, area, position, quests, hasToken);
            if (!g_farm)
            {
                std::vector<nav::Vec3> here; for (const auto& g : goals) if (g.via.empty() && g.Walkable() && g.kind != "talk" && g.kind != "area") here.push_back(g.final);
                const size_t before = g_index.visits.done.size(); g_index.visits.Update(area, position, here, now);
                if (g_index.visits.done.size() > before) { const auto& s = g_index.visits.done.back(); Log("visited %.0f %.0f, on to the next place if there is one", s.pos.x, s.pos.z); }
            }
            state.goals = goals;
            if (const auto* pick = g_farm ? nullptr : selection.Pick(goals)) { state.current = *pick; state.have = true; state.locked = selection.pinned; }
            state.hunt = g_hunt; state.ascendant = g_hunt && g_ascendant;
            if (g_hunt)
            {
                for (const auto& a : g_index.achievements)
                    if (state.have && a.quest == state.current.quest)
                    {
                        state.next = Wide(a.hint);
                        const Ptr info = GameInfo && Challenge && *p_engine ? GameInfo(*p_engine) : nullptr; const int challenge = info ? int(Challenge(info)) : -1;
                        if (static int seen = -2; seen != challenge) { seen = challenge; Log("challenge %d", challenge); }
                        if (a.ascendant && !a.anywhere && challenge >= 0 && challenge != 3) state.next = L"Ascendant mode is off, kills do not count"; // 3: what the game's scripts ask for
                        if (!a.count.empty()) state.next += L" (" + std::to_wstring(std::count_if(a.count.begin(), a.count.end(), hasToken)) + L" of " + std::to_wstring(a.count.size()) + L")";
                    }
                if (!state.have) { state.have = true; state.current.quest = "none"; state.current.label = "None left to lead to here"; state.current.cost = std::numeric_limits<float>::infinity(); state.detail = L"See ACHIEVEMENTS.md for the rest"; }
            }
            if (state.have && !g_farm && !goals.empty())
            {
                const auto ids = riftgates();
                const auto best = nav::BestRift(g_index, nav::Places(g_index, quests, state.current.quest, state.current.task, hasToken),
                    [&](const std::string& uid) { return ids.count(uid) != 0; });
                if (best.rift) { state.rift = *best.rift; state.haveRift = true; state.riftCost = best.cost; }
                static size_t known = ~size_t(0);
                if (known != ids.size())
                {
                    known = ids.size();
                    Log("%zu riftgates unlocked, %zu of them on the map", known, size_t(std::count_if(g_index.rifts.begin(), g_index.rifts.end(), [&](const auto& r) { return ids.count(r.uid) != 0; })));
                }
            }
            // One line per change: every tracked step with its open objectives, and where it leads ("?" when no place is known).
            static std::string lastLog; std::string text = std::to_string(state.names.size()) + " tracked quests, " + std::to_string(goals.size()) + " goals; ";
            if (g_farm) text = "farming: ";
            else for (const auto& [quest, info] : quests)
            {
                if (!info.tracked) continue;
                text += quest.substr(quest.rfind('/') + 1) + ":";
                for (const auto& [id, open] : info.tasks)
                {
                    text += std::to_string(id) + "["; for (int k : open) text += std::to_string(k); text += "]";
                    const auto g = std::find_if(goals.begin(), goals.end(), [&](const auto& x) { return x.quest == quest && x.task == id; });
                    text += "=" + (g == goals.end() ? "?" : g->label) + ",";
                }
                text += " ";
            }
            text += state.have ? "-> " + state.current.label + (state.current.via.empty() ? "" : " via " + state.current.via) : "-> none";
            if (state.haveRift) text += " riftgate " + state.rift.name;
            if (state.locked) text += " (locked)"; else if (selection.held && !g_farm) text += " (stepped)";
            if (g_farm && g_routes.Now()) { using P = const char*; const auto& g = g_routes.guides[g_routes.at]; text += P(g.finished ? " finished" : g.started ? " following" : " to the start"); }
            if (text != lastLog) { Log("%s", text.c_str()); lastLog = text; }
        }
        state.time = now;
        {
            // For the app, and for remembering the route next time.
            std::string text = std::string("mode\t") + (g_farm ? "farm" : g_hunt ? g_ascendant ? "ascendant" : "achievement" : "quest") + "\nroute\t" + (g_routes.Now() ? g_routes.Now()->name : "") + "\nplaying\t" + (state.area >= 0 ? "1" : "0") + "\ndone";
            for (size_t i : g_routes.run) if (g_routes.Done(i)) text += "\t" + g_routes.routes[i].name;
            text += "\n";
            app::Hold h(g_app.lock); g_app.status = std::move(text);
        }
        AcquireSRWLockExclusive(&g_lock); g_shared = std::move(state); ReleaseSRWLockExclusive(&g_lock);
    }

    // ---- drawing ----
    void Fan(Ptr canvas, const Vec2* points, size_t count, const Color& color)
    { const Vec2* view[3]{ points, points + count, points + count }; TriFan(canvas, view, &color); }

    void Star(Ptr canvas, Vec2 c, float radius, const Color& color)
    {
        Vec2 v[12]; v[0] = c;
        for (int i = 0; i <= 10; ++i)
        { const float a = -1.5707963f + (i % 10) * .62831853f, r = i % 2 ? radius * .43f : radius; v[i + 1] = { c.x + cosf(a) * r, c.y + sinf(a) * r }; }
        Fan(canvas, v, 12, color);
    }
    // Notched arrowhead: a fan around the notch keeps the concave outline valid. d is a unit vector.
    void Arrow(Ptr canvas, Vec2 c, Vec2 d, float size, const Color& color)
    {
        const Vec2 n{ -d.y, d.x };
        auto at = [&](float along, float side) { return Vec2{ c.x + d.x * along * size + n.x * side * size, c.y + d.y * along * size + n.y * side * size }; };
        const Vec2 v[]{ at(-.35f, 0), at(-.8f, -.75f), at(1, 0), at(-.8f, .75f) };
        Fan(canvas, v, 4, color);
    }
    void Stroke(Ptr canvas, const nav::Line& l, float width, const Color& color)
    { const auto q = nav::Quad(l, width); const Vec2 v[]{ { q[0].x, q[0].y }, { q[1].x, q[1].y }, { q[2].x, q[2].y }, { q[3].x, q[3].y } }; Fan(canvas, v, 4, color); }
    // The walked trail or the farm route for the drawing thread, copied only when it changed so the game thread never waits.
    const std::vector<nav::Spot>& DrawnTrail()
    {
        static thread_local std::vector<nav::Spot> points; static thread_local uint64_t seen = ~0ull;
        AcquireSRWLockShared(&g_trailLock); if (seen != g_trail.version) { points = nav::Spots(g_trail.points); seen = g_trail.version; } ReleaseSRWLockShared(&g_trailLock);
        return points;
    }
    const std::vector<nav::Spot>& DrawnRoute()
    {
        static thread_local std::vector<nav::Spot> points; static thread_local uint64_t seen = ~0ull;
        AcquireSRWLockShared(&g_trailLock); if (seen != g_routeVersion) { points = nav::Spots(g_routeLine); seen = g_routeVersion; } ReleaseSRWLockShared(&g_trailLock);
        return points;
    }
    const Color kTrail{ 1, .93f, .2f, .8f }, kRoute{ .35f, .72f, 1, .85f }, kTrailFaint{ 1, .93f, .2f, .55f }, kRouteFaint{ .35f, .72f, 1, .7f }; // walked, farm route; on the minimap
    const Color kDark{ .03f, .05f, .08f, .9f }, kGold{ 1, .82f, .3f, 1 }, kTeal{ .3f, .85f, .8f, .9f }, kDone{ .45f, .85f, .4f, 1 }, kHunt{ .8f, .6f, 1, 1 }, kAscendant{ 1, .5f, .4f, 1 }, kWhite{ .92f, .94f, .97f, 1 };

    std::wstring ModeName(const Shared& state) { return state.ascendant ? L"Ascendant achievements" : L"Achievement mode"; }
    float TextWidth(const std::wstring& s, float px) { return s.size() * px * .5f; }
    void Text(Ptr canvas, float x, float y, const std::wstring& s, const Color& color, float ox, float oy)
    {
        static const std::string style = "records/ui/styles/text/style_textwhite_sizes.dbr";
        const GameString<wchar_t> text(s); const GameString<char> font(style);
        DrawText2d(canvas, int(x - ox) + 1, int(y - oy) + 1, &text, &font, &kDark, 0);
        DrawText2d(canvas, int(x - ox), int(y - oy), &text, &font, &color, 0);
    }
    void Draw(Ptr canvas, const Rect& compass, int width, int height)
    {
        HWND window;
        if (!g_visible || !OurWindow(window)) return;
        Shared state; MapBasis basis;
        AcquireSRWLockShared(&g_lock); state = g_shared; basis = g_basis; ReleaseSRWLockShared(&g_lock);
        const auto now = GetTickCount64();
        if (now - state.time > 1500) return;
        const Ptr engine = *p_gameEngine; const Ptr player = engine ? GetMainPlayer(engine) : nullptr;
        WorldVec3 local{}; nav::Vec3 position;
        if (!player || !PlayerPosition(player, local, position)) return;
        if (basis.time && now - basis.time < 500 && (g_showMiniTrail || state.farm))
        {
            const float radius = compass.w * .5f, scale = std::clamp(compass.w / 230.f, .75f, 2.25f), reach = radius * .95f, zoom = hypotf(basis.x.x, basis.x.y);
            const nav::Corner x{ basis.x.x, basis.x.y }, z{ basis.z.x, basis.z.y };
            auto lines = [&](const std::vector<nav::Spot>& points, float wide, const Color& color) {
                for (const auto& l : nav::Around(points, state.area, position, reach / zoom, reach, x, z))
                    Stroke(canvas, { compass.x + radius + l.ax, compass.y + radius + l.ay, compass.x + radius + l.bx, compass.y + radius + l.by }, wide * scale, color); };
            if (state.farm) lines(DrawnRoute(), 2.4f, kRouteFaint);
            if (g_showMiniTrail) lines(DrawnTrail(), 1.5f, kTrailFaint);
        }
        if (!state.have) return;
        const Ptr camera = GetCamera(engine);
        const Viewport view{ 0, 0, width, height };
        const float ox = At<float>(canvas, g_canvasX), oy = At<float>(canvas, g_canvasY), ui = height / 1080.f;
        auto project = [&](const nav::Vec3& world) {
            const WorldVec3 w{ local.region, { local.pos.x + world.x - position.x, local.pos.y + world.y - position.y, local.pos.z + world.z - position.z } };
            Vec2 out{}; WorldProject(camera, &out, &w, &view); return out; };
        // On-screen direction of a world heading, measured one short step from the player.
        const Vec2 self = project(position);
        auto heading = [&](const nav::Vec3& to, Vec2& d) {
            const float dist = nav::FlatDistance(position, to);
            if (dist < .5f) return false;
            const Vec2 p = project({ position.x + (to.x - position.x) / dist * 2, position.y, position.z + (to.z - position.z) / dist * 2 });
            d = { p.x - self.x, p.y - self.y };
            const float n = hypotf(d.x, d.y);
            if (!std::isfinite(n) || n < .01f) return false;
            d = { d.x / n, d.y / n }; return true; };

        if (g_showMinimap)
        {
            const float radius = compass.w * .5f, scale = std::clamp(compass.w / 230.f, .75f, 2.25f);
            const Vec2 center{ compass.x + radius, compass.y + radius };
            const bool live = basis.time && now - basis.time < 500;
            for (size_t i = 0; i <= state.goals.size() && i <= 24; ++i)
            {
                const bool chosen = i == std::min<size_t>(state.goals.size(), 24); // drawn last, on top
                const auto& goal = chosen ? state.current : state.goals[i];
                if (!goal.Walkable() || (!chosen && goal.quest == state.current.quest && goal.task == state.current.task)) continue;
                const float dx = goal.next.x - position.x, dz = goal.next.z - position.z;
                Vec2 p{ dx * basis.x.x + dz * basis.z.x, dx * basis.x.y + dz * basis.z.y }, d{};
                const float reach = hypotf(p.x, p.y);
                const Color& color = chosen ? kGold : kTeal; const float size = (chosen ? 8.f : 5.5f) * scale;
                if (state.along && (!live || reach <= radius * .95f)) continue; // only an arrow back when the route is out of sight
                if (live && reach <= radius * .95f)
                {
                    p = { center.x + p.x, center.y + p.y };
                    Star(canvas, p, size + scale * 1.5f, kDark); Star(canvas, p, size, color);
                    continue;
                }
                if (live) d = { p.x / reach, p.y / reach };
                else if (!heading(goal.next, d)) continue;
                p = { center.x + d.x * radius * 1.06f, center.y + d.y * radius * 1.06f };
                Arrow(canvas, p, d, size + scale * 2, kDark); Arrow(canvas, p, d, size, color);
            }
        }
        const auto& goal = state.current;
        const float distance = nav::FlatDistance(position, goal.next);
        if (g_showArrow && goal.Walkable() && std::isfinite(self.x) && std::isfinite(self.y))
        {
            const float size = 20 * ui, bob = sinf(now % 100000 * .006f) * 4 * ui;
            Vec2 d{};
            const Vec2 spot = project(goal.next);
            if (distance < 14 && std::isfinite(spot.x) && std::isfinite(spot.y))
            {
                const Vec2 p{ spot.x, spot.y - 95 * ui + bob }; d = { 0, 1 };
                Arrow(canvas, p, d, size + 4 * ui, kDark); Arrow(canvas, p, d, size, kGold);
            }
            else if (heading(goal.next, d))
            {
                const float r = 165 * ui + bob;
                const Vec2 p{ self.x + d.x * r, self.y - 45 * ui + d.y * r * .8f };
                Arrow(canvas, p, d, size + 4 * ui, kDark); Arrow(canvas, p, d, size, kGold);
            }
        }
        if (g_showText)
        {
            const auto name = state.names.find(goal.quest);
            std::wstring lines[4]{ name == state.names.end() ? L"" : name->second, Wide(goal.label), L"", state.next };
            lines[2] = std::to_wstring(int(distance)) + L" m";
            if (!goal.via.empty()) lines[2] += L" to " + Wide(goal.via);
            if (!goal.Walkable()) lines[2] = state.haveRift ? L"Riftgate: " + Wide(state.rift.name) : L"No known way there yet";
            if (state.farm) lines[0] = state.head;
            if (state.hunt) lines[0] = lines[0].empty() ? ModeName(state) : ModeName(state) + L": " + lines[0]; // never to be taken for a quest
            if (state.farm || goal.quest == "none") lines[2] = state.detail;
            if (state.locked) lines[2] += L"  (locked)";
            const float px = 16 * ui; float w = 0;
            for (const auto& l : lines) w = std::max(w, TextWidth(l, px));
            const float x = compass.x - w - 34 * ui, y = compass.y + 12 * ui, step = 22 * ui;
            const Rect box{ x - 8 * ui - ox, y - 6 * ui - oy, w + 16 * ui, step * (state.next.empty() ? 3 : 4) + 10 * ui }; const Color shade{ .03f, .05f, .08f, .55f };
            FillRect(canvas, &box, &shade);
            Text(canvas, x, y, lines[0], state.ascendant ? kAscendant : state.hunt ? kHunt : kWhite, ox, oy);
            Text(canvas, x, y + step, lines[1], kGold, ox, oy);
            Text(canvas, x, y + step * 2, lines[2], kTeal, ox, oy);
            if (!state.next.empty()) Text(canvas, x, y + step * 3, lines[3], kWhite, ox, oy);
        }
        static bool logged = false;
        if (!logged) { logged = true; Log("first draw: compass %.0f,%.0f %.0f screen %dx%d self %.0f,%.0f map basis %.3f %.3f %.3f %.3f",
            compass.x, compass.y, compass.w, width, height, self.x, self.y, basis.x.x, basis.x.y, basis.z.x, basis.z.y); }
    }

    // ---- map window ----
    void Mark(Ptr canvas, const Rect& pane, Vec2 p, bool chosen, float s)
    {
        const Color& color = chosen ? kGold : kTeal; const float size = (chosen ? 13 : 8) * s, edge = size * 1.6f;
        const Vec2 in{ std::clamp(p.x, pane.x + edge, pane.x + pane.w - edge), std::clamp(p.y, pane.y + edge, pane.y + pane.h - edge) };
        if (p.x >= pane.x && p.x <= pane.x + pane.w && p.y >= pane.y && p.y <= pane.y + pane.h)
        {
            if (chosen)
            {
                const Vec2 tip{ p.x, p.y - 32 * s + sinf(GetTickCount64() % 100000 * .006f) * 4 * s };
                Arrow(canvas, tip, { 0, 1 }, size + 3 * s, kDark); Arrow(canvas, tip, { 0, 1 }, size, color);
            }
            return;
        }
        if (!chosen) return;
        const Vec2 d{ p.x - in.x, p.y - in.y }; const float n = hypotf(d.x, d.y); // off the visible part: point there from the edge
        if (n < .01f) return;
        Arrow(canvas, in, { d.x / n, d.y / n }, size + 3 * s, kDark); Arrow(canvas, in, { d.x / n, d.y / n }, size, color);
    }

    void DrawMap(Ptr canvas, int width, int height)
    {
        HWND window; const auto now = GetTickCount64();
        if (!g_showMap || !g_visible || !OurWindow(window) || now - g_map.frameTime > 250 || now - g_map.viewTime > 250) return;
        // Our shapes are placed in screen pixels, so only draw while the canvas covers the whole screen.
        const Viewport v = *GetViewport(canvas);
        if (v.x || v.y || abs(v.w - width) > 2 || abs(v.h - height) > 2)
        {
            static int logged; if (logged++ < 3) Log("map draw skipped: viewport %d,%d %dx%d", v.x, v.y, v.w, v.h);
            return;
        }
        Shared state; AcquireSRWLockShared(&g_lock); state = g_shared; ReleaseSRWLockShared(&g_lock);
        if (now - state.time > 1500) return;
        const Rect pane = g_map.Pane(); const float s = pane.w / 965;
        const float ox = At<float>(canvas, g_canvasX), oy = At<float>(canvas, g_canvasY);
        if (g_map.view == MapView::Local)
        {
            AcquireSRWLockShared(&g_marksLock); const auto trail = g_map.trail, route = g_map.route; ReleaseSRWLockShared(&g_marksLock);
            for (const auto& l : route) Stroke(canvas, { pane.x + l.ax, pane.y + l.ay, pane.x + l.bx, pane.y + l.by }, std::max(1.f, 1.3f * s), kRoute);
            for (const auto& l : trail) Stroke(canvas, { pane.x + l.ax, pane.y + l.ay, pane.x + l.bx, pane.y + l.by }, std::max(1.f, .9f * s), kTrail);
        }
        if (!state.have) return;
        std::wstring text;
        if (g_map.view == MapView::Rifts)
        {
            auto at = [&](const nav::Rift& r) { return Vec2{ g_map.origin.x + (r.mapX + g_map.iconShift.x) * g_map.scale, g_map.origin.y + (r.mapY + g_map.iconShift.y) * g_map.scale }; };
            // Done ones: a green tick on the riftgate, unless another route that is not done starts there too.
            for (const auto& o : state.done)
            {
                auto same = [&](const nav::Rift& r) { return r.uid == o.uid; }; const Vec2 p = at(o);
                if ((state.haveRift && same(state.rift)) || std::any_of(state.others.begin(), state.others.end(), same)) continue;
                if (p.x < pane.x || p.x > pane.x + pane.w || p.y < pane.y || p.y > pane.y + pane.h) continue;
                const nav::Line down{ p.x - 11 * s, p.y - 1 * s, p.x - 3 * s, p.y + 8 * s }, up{ p.x - 4 * s, p.y + 8 * s, p.x + 13 * s, p.y - 12 * s };
                for (const auto& l : { down, up }) Stroke(canvas, l, 9 * s, kDark);
                for (const auto& l : { down, up }) Stroke(canvas, l, 5 * s, kDone);
                Text(canvas, p.x + 16 * s, p.y - 10 * s, L"done", kDone, ox, oy);
            }
            // The rest of a run: small teal arrows, take any of them.
            for (const auto& o : state.others)
            {
                if (state.haveRift && o.uid == state.rift.uid) continue;
                const Vec2 p{ g_map.origin.x + (o.mapX + g_map.iconShift.x) * g_map.scale, g_map.origin.y + (o.mapY + g_map.iconShift.y) * g_map.scale - 26 * s };
                if (p.x < pane.x || p.x > pane.x + pane.w || p.y < pane.y || p.y > pane.y + pane.h) continue;
                Arrow(canvas, p, { 0, 1 }, 10 * s, kDark); Arrow(canvas, p, { 0, 1 }, 8 * s, kTeal);
            }
            if (state.haveRift)
            {
                const Vec2 p{ g_map.origin.x + (state.rift.mapX + g_map.iconShift.x) * g_map.scale, g_map.origin.y + (state.rift.mapY + g_map.iconShift.y) * g_map.scale };
                Mark(canvas, pane, p, true, s);
                text = Wide(state.rift.name) + L" for " + (state.riftFor.empty() ? Wide(state.current.label) : L"the next route, " + Wide(state.riftFor));
                if (state.riftFor.empty() && state.current.cost < state.riftCost) text += L" (closer on foot)";
            }
            else if (state.farm) text = Wide(state.current.label) + L": " + state.detail;
            else text = L"No unlocked riftgate leads to " + Wide(state.current.label);
        }
        else
        {
            AcquireSRWLockShared(&g_marksLock); const auto marks = g_map.marks; ReleaseSRWLockShared(&g_marksLock);
            for (const auto& [p, chosen] : marks)
            {
                const Vec2 at{ pane.x + p.x, pane.y + p.y };
                if (at.x >= pane.x && at.x <= pane.x + pane.w && at.y >= pane.y && at.y <= pane.y + pane.h)
                { const float size = (chosen ? 9 : 6) * s; Star(canvas, at, size + 2 * s, kDark); Star(canvas, at, size, chosen ? kGold : kTeal); }
                Mark(canvas, pane, at, chosen, s);
            }
            text = Wide(state.current.label);
            if (state.farm) text += L": " + state.detail;
            else if (!state.current.Walkable()) text += state.haveRift ? L": take the riftgate to " + Wide(state.rift.name) : L": no known way there yet";
            else if (!state.current.via.empty()) text = Wide(state.current.via) + L" towards " + text;
        }
        if (state.hunt) text = ModeName(state) + L": " + (state.current.quest == "none" ? Wide(state.current.label) : text);
        const float ui = height / 1080.f, w = TextWidth(text, 16 * ui), x = pane.x + 14 * s, y = pane.y + 12 * s;
        const Rect box{ x - 8 * ui - ox, y - 6 * ui - oy, w + 16 * ui, 30 * ui }; const Color shade{ .03f, .05f, .08f, .75f };
        FillRect(canvas, &box, &shade); Text(canvas, x, y, text, state.ascendant ? kAscendant : state.hunt ? kHunt : kGold, ox, oy);
    }

    // Follows the map window's own drawing, in screen pixels.
    void MapPicture(Ptr canvas, int role, const Rect& dst, const Rect& src, int width, int height)
    {
        const auto now = GetTickCount64();
        if (role == kMapFrame) { g_map.frame = dst; g_map.frameTime = now; return; }
        if (now - g_map.frameTime > 250) return;
        if (role >= kSection)
        {
            const auto& section = g_index.sections[role - kSection];
            if (!(src.w > 0) || !(dst.w > 0)) return;
            g_map.scale = dst.w / src.w;
            g_map.origin = { dst.x - (section.x + src.x) * g_map.scale, dst.y - (section.y + src.y) * g_map.scale };
            g_map.view = MapView::Rifts; g_map.viewTime = now; g_map.pending = true;
            static int logged; if (logged++ < 3) Log("riftgate map: section %s at %.0f,%.0f %.0fx%.0f from %.0f,%.0f %.0fx%.0f, frame %.0f,%.0f %.0f", section.texture.c_str(),
                dst.x, dst.y, dst.w, dst.h, src.x, src.y, src.w, src.h, g_map.frame.x, g_map.frame.y, g_map.frame.w);
            return;
        }
        if (role >= kRiftIcon && role < kSection && g_map.view == MapView::Rifts)
        {
            // Learn whether listed locations mean the icon's corner or centre; skip gates too close together to tell apart.
            const float x = (dst.x + dst.w / 2 - g_map.origin.x) / g_map.scale, y = (dst.y + dst.h / 2 - g_map.origin.y) / g_map.scale;
            const nav::Rift* nearest = nullptr; float first = 1e9f, second = 1e9f;
            for (const auto& r : g_index.rifts)
            { const float d = hypotf(r.mapX - x, r.mapY - y); if (d < first) { second = first; first = d; nearest = &r; } else second = std::min(second, d); }
            if (nearest && first < 20 && second > 45)
            {
                g_map.iconShift = { x - nearest->mapX, y - nearest->mapY };
                static bool logged; if (!logged) { logged = true; Log("riftgate icons sit %.1f,%.1f from their listed location (%s)", g_map.iconShift.x, g_map.iconShift.y, nearest->name.c_str()); }
            }
        }
        // Once with the map's own icons, and again with the button below it so nothing drawn later covers the mark.
        const bool button = role >= kMapSwitch && role < kRiftIcon;
        if (g_map.pending || button)
        {
            g_map.pending = false; DrawMap(canvas, width, height);
            static bool logged; if (button && !logged && now - g_map.viewTime < 250) { logged = true; Log("map button drawn after the map: yes"); }
        }
    }

    // Local map: the same camera that places the game's icons places our goals.
    void SampleLocalMap(const void* camera, const Viewport* viewport, Ptr region, const char* source)
    {
        if (!region) return;
        Shared state; AcquireSRWLockShared(&g_lock); state = g_shared; ReleaseSRWLockShared(&g_lock);
        std::vector<std::pair<Vec2, bool>> marks;
        const nav::Vec3 o{ float(At<int>(region, 0x3c)), float(At<int>(region, 0x40)), float(At<int>(region, 0x44)) };
        auto add = [&](const nav::Goal& g, bool chosen) {
            if (!g.Walkable()) return;
            const nav::Vec3 p{ g.next.x - o.x, g.next.y - o.y, g.next.z - o.z }; Vec2 out{};
            o_CameraProject(camera, &out, &p, viewport);
            if (std::isfinite(out.x) && std::isfinite(out.y)) marks.push_back({ out, chosen }); };
        for (const auto& g : state.goals) if (g.quest != state.current.quest || g.task != state.current.task) add(g, false);
        if (state.have && !state.along) add(state.current, true);
        const Rect pane = g_map.Pane(); // the picture may be drawn smaller and stretched to the pane
        for (auto& [p, _] : marks) p = { p.x * pane.w / viewport->w, p.y * pane.h / viewport->h };
        std::vector<nav::Line> trail, route;
        auto place = [&](const nav::Vec3& at) {
            const nav::Vec3 p{ at.x - o.x, at.y - o.y, at.z - o.z }; Vec2 out{}; o_CameraProject(camera, &out, &p, viewport);
            return std::pair{ out.x * pane.w / viewport->w, out.y * pane.h / viewport->h }; };
        if (g_showTrail)
        {
            trail = nav::Lines(DrawnTrail(), state.area, pane.w, pane.h, 3, 1500, place);
        }
        if (state.farm)
        {
            route = nav::Lines(DrawnRoute(), state.area, pane.w, pane.h, 3, 1000, place);
        }
        g_map.view = MapView::Local; g_map.viewTime = GetTickCount64(); g_map.pending = true;
        static ULONGLONG logged; static int lines;
        if (lines < 40 && g_map.viewTime - logged > 2000) { logged = g_map.viewTime; ++lines; Log("local map (%s): viewport %d,%d %dx%d pane %.0f,%.0f %.0fx%.0f, %zu marks, %zu trail lines, chosen at %.0f,%.0f", source, viewport->x, viewport->y, viewport->w, viewport->h,
            pane.x, pane.y, pane.w, pane.h, marks.size(), trail.size(), marks.empty() ? 0 : marks.back().first.x, marks.empty() ? 0 : marks.back().first.y); }
        AcquireSRWLockExclusive(&g_marksLock); g_map.marks.swap(marks); g_map.trail.swap(trail); g_map.route.swap(route); ReleaseSRWLockExclusive(&g_marksLock);
    }

    // A fault in our code must not take the game down: report it once and switch off.
    std::atomic<bool> g_failed{ false };
    void Failed(const char* where) { if (!g_failed.exchange(true)) Log("fault in %s; Q-Route is off until restart", where); }
    void SafeTick() { __try { Tick(); } __except (EXCEPTION_EXECUTE_HANDLER) { Failed("tick"); } }
    void SafeDraw(Ptr canvas, const Rect& compass, int w, int h) { __try { Draw(canvas, compass, w, h); } __except (EXCEPTION_EXECUTE_HANDLER) { Failed("draw"); } }
    void SafeMap(Ptr canvas, int role, const Rect& dst, const Rect& src, int w, int h) { __try { MapPicture(canvas, role, dst, src, w, h); } __except (EXCEPTION_EXECUTE_HANDLER) { Failed("map"); } }
    void SafeLocalMap(const void* camera, const Viewport* viewport, Ptr region, const char* source) { __try { SampleLocalMap(camera, viewport, region, source); } __except (EXCEPTION_EXECUTE_HANDLER) { Failed("local map"); } }

    // ---- hooks ----
    void LuaUpdate(Ptr manager, int argument) { o_LuaUpdate(manager, argument); if (!g_failed) SafeTick(); }

    const void* SeeTexture(const void* resource, const void* texture)
    {
        const char* path = resource && texture ? ResourceFileName(resource) : nullptr;
        if (!path) return texture;
        const char* name = path;
        for (const char* c = path; *c; ++c) if (*c == '/' || *c == '\\') name = c + 1;
        if (_strnicmp(name, "hud_compassfloating", 19) == 0)
        {
            if (_stricmp(name + 19, "large.tex") == 0) g_textures[kCompassLarge] = texture;
            else if (_stricmp(name + 19, ".tex") == 0) g_textures[kCompass] = texture;
        }
        else if (_strnicmp(name, "riftgate_", 9) == 0)
        {
            static const char* const exact[]{ "windowbackgroundimage.tex", "switchmap01_up.tex", "switchmap01_over.tex", "switchmap01_down.tex" };
            for (int i = 0; i < 4; ++i) if (_stricmp(name + 9, exact[i]) == 0) g_textures[kMapFrame + i] = texture;
            for (size_t i = 0; i < g_index.sections.size() && kSection + i < kRoles; ++i)
                if (_stricmp(name, g_index.sections[i].texture.c_str()) == 0) g_textures[kSection + i] = texture;
        }
        else if (_strnicmp(name, "icon_riftgate", 13) == 0)
        {
            static const char* const icons[]{ "up.tex", "over.tex", "down.tex" };
            for (int i = 0; i < 3; ++i) if (_stricmp(name + 13, icons[i]) == 0) g_textures[kRiftIcon + i] = texture;
        }
        return texture;
    }
    const void* Texture(const void* r) { return SeeTexture(r, o_Texture(r)); }
    const void* TextureFrame(const void* r, int frame) { return SeeTexture(r, o_TextureFrame(r, frame)); }

    void ShadedRect(Ptr canvas, const Rect* dst, const Rect* src, const void* texture, const void* shader, const void* name, const Color* color, float value)
    {
        o_ShadedRect(canvas, dst, src, texture, shader, name, color, value);
        if (!texture || g_failed || !dst || !src) return;
        int role = 0;
        while (role < kRoles && texture != g_textures[role].load(std::memory_order_relaxed)) ++role;
        if (role == kRoles && !g_map.pending) return;
        const Ptr graphics = *p_engine ? GetGraphics(*p_engine) : nullptr;
        if (!graphics) return;
        const int width = GraphicsWidth(graphics), height = GraphicsHeight(graphics);
        const Rect screen{ dst->x + At<float>(canvas, g_canvasX), dst->y + At<float>(canvas, g_canvasY), dst->w, dst->h };
        if (role > kCompass) { SafeMap(canvas, role == kRoles ? -1 : role, screen, *src, width, height); return; }
        const int kind = role;
        // The artwork has transparent padding around the round map: 260/371 and 174/247 pixels.
        const float full = kind ? 247.f : 371.f, round = kind ? 174.f : 260.f;
        if (fabsf(src->w - full) > .01f || fabsf(src->h - full) > .01f || !(dst->w >= 64 && dst->w <= 4096)) return;
        const float d = dst->w * round / full, pad = (dst->w - d) * .5f;
        SafeDraw(canvas, { screen.x + pad, screen.y + pad, d, d }, width, height);
    }

    // Whether a picture of this size, drawn while the map window is open, is the local map: its shape, at most the pane's size.
    bool MapSized(const Viewport* v)
    {
        if (!v || v->w <= 0 || v->h <= 0 || GetTickCount64() - g_map.frameTime > 250) return false;
        const float part = v->w / g_map.Pane().w, shape = float(v->h) / v->w;
        return part > .45f && part < 1.15f && fabsf(shape - 600.f / 965) < .1f;
    }
    void NoteView(const char* source, const void* camera, const Viewport* v)
    {
        static std::set<std::string> seen; static SRWLOCK lock = SRWLOCK_INIT;
        if (GetTickCount64() - g_map.frameTime > 250 || seen.size() >= 20) return;
        char text[128]; snprintf(text, sizeof text, "map window open, %s: camera type %d, viewport %d,%d %dx%d", source, At<int>(camera, 0), v->x, v->y, v->w, v->h);
        AcquireSRWLockExclusive(&lock); const bool fresh = seen.insert(text).second; ReleaseSRWLockExclusive(&lock);
        if (fresh) Log("%s", text);
    }

    void* CameraFrustum(const void* camera, void* out, const Viewport* viewport)
    {
        if (!g_failed && camera && viewport && GetTickCount64() - g_map.frameTime < 250)
        {
            NoteView("frustum", camera, viewport);
            if (MapSized(viewport)) { memcpy(t_mapCamera.camera, camera, sizeof t_mapCamera.camera); t_mapCamera.view = *viewport; t_mapCamera.time = GetTickCount64(); }
        }
        return o_CameraFrustum(camera, out, viewport);
    }
    void DetailMap(Ptr engine, void* output, const void* frustum)
    {
        o_DetailMap(engine, output, frustum); t_sampleMap = true; t_mapRegion = frustum ? At<Ptr>(frustum, 0) : nullptr;
        if (t_mapCamera.time && GetTickCount64() - t_mapCamera.time < 100 && !g_failed) SafeLocalMap(t_mapCamera.camera, &t_mapCamera.view, t_mapRegion, "frustum");
        t_mapCamera.time = 0;
    }

    // The minimap projects its icons with an orthographic camera right after collecting them.
    Vec2* CameraProject(const void* camera, Vec2* out, const nav::Vec3* point, const Viewport* viewport)
    {
        if (t_sampleMap && camera && viewport)
        {
            NoteView("icons", camera, viewport);
            if (MapSized(viewport))
            {
                t_sampleMap = false;
                if (!g_failed) SafeLocalMap(camera, viewport, t_mapRegion, "icons");
                return o_CameraProject(camera, out, point, viewport);
            }
        }
        if (t_sampleMap && camera && viewport && At<int>(camera, 0) == 1)
        {
            t_sampleMap = false;
            const nav::Vec3 o{ At<float>(camera, 0x28), 0, At<float>(camera, 0x30) }, px{ o.x + 16, 0, o.z }, pz{ o.x, 0, o.z + 16 };
            Vec2 a{}, x{}, z{};
            o_CameraProject(camera, &a, &o, viewport); o_CameraProject(camera, &x, &px, viewport); o_CameraProject(camera, &z, &pz, viewport);
            MapBasis b{ { (x.x - a.x) / 16, (x.y - a.y) / 16 }, { (z.x - a.x) / 16, (z.y - a.y) / 16 }, GetTickCount64() };
            const float lx = hypotf(b.x.x, b.x.y), lz = hypotf(b.z.x, b.z.y);
            if (lx > .05f && lx < 100 && fabsf(lx - lz) < lx * .05f)
            { AcquireSRWLockExclusive(&g_lock); g_basis = b; ReleaseSRWLockExclusive(&g_lock); }
        }
        return o_CameraProject(camera, out, point, viewport);
    }

    template<class T> bool Bind(T& out, HMODULE module, const char* name)
    {
        out = reinterpret_cast<T>(GetProcAddress(module, name));
        if (!out) Log("missing export %s", name);
        return out != nullptr;
    }
    bool Code(const void* function, size_t offset, std::initializer_list<unsigned char> bytes, const char* what)
    {
        if (function && std::equal(bytes.begin(), bytes.end(), static_cast<const unsigned char*>(function) + offset)) return true;
        Log("this game build changed %s", what); return false;
    }

    bool Install(HMODULE engine, HMODULE game)
    {
        void *lua, *texture, *frame, *shaded, *project, *detail, *frustum, *getQuests, *worldPosition;
        bool ok = true;
#define BIND(target, module, name) ok &= Bind(target, module, name)
        BIND(p_gameEngine, game, "?gGameEngine@GAME@@3PEAVGameEngine@1@EA");
        BIND(p_engine, engine, "?gEngine@GAME@@3PEAVEngine@1@EA");
        BIND(p_questRepository, game, "?s_instance@?$Singleton@VQuest2Repository@GAME@@@GAME@@0PEAVQuest2Repository@2@EA");
        BIND(GetMainPlayer, game, "?GetMainPlayer@GameEngine@GAME@@QEBAPEAVPlayer@2@XZ");
        BIND(ObjectId, engine, "?GetObjectId@Object@GAME@@QEBAIXZ");
        BIND(IsGameLoading, game, "?IsGameLoading@GameEngine@GAME@@QEBA_NXZ");
        BIND(GetCamera, game, "?GetCamera@GameEngine@GAME@@QEAAPEAVGameCamera@2@XZ");
        BIND(GetCoords, engine, "?GetCoords@Entity@GAME@@QEBA?AVWorldCoords@2@XZ");
        BIND(GetLoadFileName, engine, "?GetLoadFileName@Region@GAME@@QEBA?AV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@XZ");
        BIND(QuestFileName, game, "?GetFileName@Quest2@GAME@@QEBAAEBV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@XZ");
        BIND(QuestName, game, "?GetName@Quest2@GAME@@QEBAAEBV?$basic_string@GU?$char_traits@G@std@@V?$allocator@G@2@@std@@XZ");
        BIND(NumTasks, game, "?GetNumTasks@Quest2@GAME@@QEBAIXZ");
        BIND(TaskByIndex, game, "?GetTaskByIndex@Quest2@GAME@@QEBAPEAVQuest2Task@2@H@Z");
        BIND(TaskUid, game, "?GetUid@Quest2Task@GAME@@QEBAIXZ");
        BIND(TaskObjectives, game, "?GetObjectives@Quest2Task@GAME@@QEBAAEBV?$vector@PEAVQuest2Objective@GAME@@@mem@@XZ");
        BIND(ObjectiveState, game, "?IsSatisfied@Quest2Objective@GAME@@QEBA?AW4Satisfied@12@XZ");
        BIND(InProgress, game, "?InProgress@Quest2Task@GAME@@QEBA_N_N@Z");
        BIND(IsTracked, game, "?IsTracked@Quest2@GAME@@QEBA_NXZ");
        BIND(PlayerHasToken, game, "?HasToken@Player@GAME@@QEAA_NAEBV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@@Z");
        BIND(ItemCount, game, "?GetItemCountInStashes@Player@GAME@@UEBAHAEBV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@AEBV?$vector@V?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@@mem@@1AEAV?$vector@I@6@_N333@Z");
        BIND(GetGraphics, engine, "?GetGraphicsEngine@Engine@GAME@@QEBAPEAVGraphicsEngine@2@XZ");
        BIND(GraphicsWidth, engine, "?GetWidth@GraphicsEngine@GAME@@QEBAHXZ");
        BIND(GraphicsHeight, engine, "?GetHeight@GraphicsEngine@GAME@@QEBAHXZ");
        BIND(ResourceFileName, engine, "?GetFileName@Resource@GAME@@QEBAPEBDXZ");
        BIND(WorldProject, engine, "?Project@WorldCamera@GAME@@QEBA?AVVec2@2@AEBVWorldVec3@2@AEBVViewport@2@@Z");
        BIND(TriFan, engine, "?RenderTriFan@GraphicsCanvas@GAME@@QEAAXAEBV?$vector@VVec2@GAME@@@mem@@AEBVColor@2@@Z");
        BIND(FillRect, engine, "?RenderRect@GraphicsCanvas@GAME@@QEAAXAEBVRect@2@AEBVColor@2@@Z");
        BIND(DrawText2d, engine, "?RenderColoredText2d@GraphicsCanvas@GAME@@QEAAXHHAEBV?$basic_string@GU?$char_traits@G@std@@V?$allocator@G@2@@std@@AEBV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@4@AEBVColor@2@W4FontLayout@2@@Z");
        BIND(GetViewport, engine, "?GetViewport@GraphicsCanvas@GAME@@QEBAAEBVViewport@2@XZ");
        BIND(TeleportIds, game, "?GetTeleportUIDs@Player@GAME@@QEBAAEBV?$vector@VUniqueId@GAME@@@mem@@XZ");
        BIND(lua, engine, "?Update@LuaManager@GAME@@QEAAXH@Z");
        BIND(texture, engine, "?GetTexture@GraphicsTexture@GAME@@QEBAPEBVRenderTexture@2@XZ");
        BIND(frame, engine, "?GetTexture@GraphicsTexture@GAME@@QEBAPEBVRenderTexture@2@H@Z");
        BIND(shaded, engine, "?RenderShadedRect@GraphicsCanvas@GAME@@QEAAXAEBVRect@2@0PEBVRenderTexture@2@PEBVGraphicsShader2@2@AEBVName@2@AEBVColor@2@M@Z");
        BIND(project, engine, "?Project@Camera@GAME@@QEBA?AVVec2@2@AEBVVec3@2@AEBVViewport@2@@Z");
        BIND(frustum, engine, "?GetFrustum@Camera@GAME@@QEBA?AVFrustum@2@AEBVViewport@2@@Z");
        BIND(detail, game, "?GetDetailMapData@GameEngine@GAME@@QEAAXAEAV?$vector@UMinimapGameNugget@GAME@@@mem@@AEBVWorldFrustum@2@@Z");
        BIND(getQuests, game, "?GetQuests@Quest2Repository@GAME@@QEAAXAEAV?$vector@PEAVQuest2@GAME@@@mem@@W4Filter@12@@Z");
        BIND(worldPosition, engine, "?GetWorldPosition@WorldVec3@GAME@@QEBA?AVVec3@2@XZ");
#undef BIND
        // Only achievement mode needs these; the rest works without.
        Bind(Steam, engine, "?Get@Steamworks@GAME@@SAPEAV12@XZ");
        Bind(SteamUnlocked, engine, "?AchievementIsUnlocked@Steamworks@GAME@@QEBA_NAEBV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@@Z");
        Bind(InCodex, game, "?GetItemInLoreCodex@Player@GAME@@QEBAIAEBV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@@Z");
        Bind(Difficulty, game, "?GetGameDifficulty@GameEngine@GAME@@QEBA?AW4GameDifficulty@2@XZ");
        Bind(GameInfo, engine, "?GetGameInfo@Engine@GAME@@QEAAPEAVGameInfo@2@XZ");
        Bind(Challenge, engine, "?GetChallenge@GameInfo@GAME@@QEBAIXZ");
        if (!ok) return false;
        // Private layouts we rely on, confirmed from the code that uses them.
        ok &= Code(getQuests, 11, { 0x48, 0x8b, 0x41, 0x08 }, "the quest list");
        ok &= Code(worldPosition, 7, { 0xf2, 0x0f, 0x10, 0x40, 0x3c }, "region coordinates");
        ok &= Code(shaded, 26, { 0xf3, 0x0f, 0x10, 0x91 }, "the canvas") && Code(shaded, 37, { 0xf3, 0x0f, 0x10, 0x89 }, "the canvas");
        ok &= Code(project, 15, { 0xf3, 0x0f, 0x10, 0x51, 0x28 }, "the camera");
        if (!ok) return false;
        g_canvasX = At<unsigned>(shaded, 30); g_canvasY = At<unsigned>(shaded, 41);
        if (g_canvasX > 4096 || g_canvasY != g_canvasX + 4) { Log("unexpected canvas offsets"); return false; }

        if (MH_Initialize() != MH_OK) { Log("MinHook failed to start"); return false; }
        struct { void* target; void* detour; void* original; } hooks[]{
            { lua, (void*)&LuaUpdate, &o_LuaUpdate }, { texture, (void*)&Texture, &o_Texture }, { frame, (void*)&TextureFrame, &o_TextureFrame },
            { shaded, (void*)&ShadedRect, &o_ShadedRect }, { project, (void*)&CameraProject, &o_CameraProject }, { detail, (void*)&DetailMap, &o_DetailMap },
            { frustum, (void*)&CameraFrustum, &o_CameraFrustum } };
        for (auto& h : hooks)
            if (MH_CreateHook(h.target, h.detour, static_cast<void**>(h.original)) != MH_OK) { Log("could not create a hook"); MH_Uninitialize(); return false; }
        if (MH_EnableHook(MH_ALL_HOOKS) != MH_OK) { Log("could not enable hooks"); MH_DisableHook(MH_ALL_HOOKS); return false; }
        return true;
    }

    DWORD WINAPI Start(void* module)
    {
        wchar_t path[1024]{}; GetModuleFileNameW(static_cast<HMODULE>(module), path, 1023);
        g_dir = path; g_dir.resize(g_dir.find_last_of(L"\\/") + 1);
        const auto ini = g_dir + L"qroute.ini";
        auto option = [&](const wchar_t* name, int fallback) { return int(GetPrivateProfileIntW(L"qroute", name, fallback, ini.c_str())); };
        g_showArrow = option(L"arrow", 1); g_showText = option(L"text", 1); g_showMinimap = option(L"minimap", 1); g_showMap = option(L"map", 1); g_showTrail = option(L"trail", 1); g_showMiniTrail = option(L"trail_minimap", 1);
        const int toggle = option(L"toggle_fkey", 9), next = option(L"next_fkey", 10);
        g_keyToggle = toggle >= 1 && toggle <= 24 ? VK_F1 + toggle - 1 : 0; g_keyNext = next >= 1 && next <= 24 ? VK_F1 + next - 1 : 0;
        // The logs of the last launches stay, as qroute.1.log (the newest) to qroute.5.log.
        auto old = [](int i) { return g_dir + (i ? L"qroute." + std::to_wstring(i) + L".log" : L"qroute.log"); };
        for (int i = 5; i > 0; --i) MoveFileExW(old(i - 1).c_str(), old(i).c_str(), MOVEFILE_REPLACE_EXISTING);
        Log("Q-Route starting");
        std::ifstream file(std::filesystem::path(g_dir + L"qroute.idx"), std::ios::binary);
        if (!g_index.Load(file)) { Log("qroute.idx is missing or invalid; run install.sh"); return 0; }
        Log("index: %zu levels, %zu doors, %zu targets, %zu riftgates, %zu map sections", g_index.levels.size(), g_index.doors.size(), g_index.targets.size(), g_index.rifts.size(), g_index.sections.size());
        std::ifstream ground(std::filesystem::path(g_dir + L"qroute.nav"), std::ios::binary);
        if (g_index.LoadWalk(ground)) Log("walking map: %zu nodes", g_index.walk.nodes.size());
        else Log("no walking map; using straight-line distances");
        HMODULE engine = nullptr, game = nullptr;
        for (int i = 0; i < 1200 && !(engine && game); ++i) { engine = GetModuleHandleW(L"Engine.dll"); game = GetModuleHandleW(L"Game.dll"); if (!(engine && game)) Sleep(100); }
        if (!engine || !game) { Log("game libraries did not load"); return 0; }
        const bool on = Install(engine, game); Log(on ? "hooks installed" : "Q-Route is off for this game build");
        if (!on) return 0;
        app::Files files{ .dir = g_dir, .index = g_index, .shared = g_app }; files.lastCommand = files.Command(); // a request from before this launch is old
        std::string route;
        for (; !g_failed; Sleep(500))
        {
            files.Once();
            std::string now; { app::Hold h(g_app.lock); const auto lines = nav::Split(g_app.status, '\n'); if (lines.size() > 1 && lines[1].size() > 6) now = lines[1].substr(6); }
            if (!now.empty() && now != route) { route = now; app::Save(g_dir + L"qroute-route.txt", [&](std::ostream& o) { o << route << "\n"; }); }
        }
        return 0;
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(module);
        if (HANDLE thread = CreateThread(nullptr, 0, Start, module, 0, nullptr)) CloseHandle(thread);
    }
    return TRUE;
}
