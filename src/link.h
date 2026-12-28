// The files Q-Route shares with its app, all in the game's x64 folder. Read and written on a thread of their own, never by the
// game's threads, and nothing here touches the character, quests or saves.
//   qroute-routes/*.route   farm routes, put there by the app or install.sh
//   qroute-trail.txt        where the player walked this session; qroute-trail.1.txt is the session before
//   qroute-run.txt          from the app: the routes to do one after another, a name per line
//   qroute-status.txt       what the mod is doing
//   qroute-cmd.txt          from the app: number, "mode" or "route", value; a new number is a new request
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <windows.h>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include "farm.h"

namespace app
{
    namespace fs = std::filesystem;
    struct Shared
    {
        SRWLOCK lock = SRWLOCK_INIT;
        // from the files, taken by the tick
        std::optional<std::vector<nav::Route>> routes; std::optional<bool> farm; std::optional<std::string> route; std::optional<std::vector<std::string>> run;
        // from the tick, written to the files
        std::vector<nav::TrailPoint> trail, previous; uint64_t trailVersion = 0; bool newSession = false;
        std::string status;
    };
    struct Hold { SRWLOCK& l; explicit Hold(SRWLOCK& x) : l(x) { AcquireSRWLockExclusive(&l); } ~Hold() { ReleaseSRWLockExclusive(&l); } };

    // Readers never see half a file.
    template<class Fill> bool Save(const fs::path& path, Fill fill)
    {
        const fs::path fresh = path.wstring() + L".new";
        { std::ofstream out(fresh, std::ios::binary | std::ios::trunc); fill(out); if (!out.flush()) return false; }
        return MoveFileExW(fresh.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
    }

    struct Files
    {
        fs::path dir; const nav::Index& index; Shared& shared;
        std::string seenRun{}, seenRoutes = "none yet", lastCommand{}, lastStatus{}; uint64_t wroteTrail = 0; ULONGLONG trailTime = 0, statusTime = 0;

        std::string Command() const { std::ifstream in(dir / L"qroute-cmd.txt", std::ios::binary); std::string line; std::getline(in, line); if (!line.empty() && line.back() == '\r') line.pop_back(); return line; }
        void Routes()
        {
            std::error_code e; std::vector<fs::path> files; std::string seen;
            for (fs::directory_iterator it(dir / L"qroute-routes", e), end; !e && it != end; it.increment(e))
                if (it->path().extension() == L".route") files.push_back(it->path());
            std::sort(files.begin(), files.end());
            for (const auto& f : files)
            { std::error_code x; const auto name = f.filename().u8string(); seen.append(name.begin(), name.end()); seen += ":" + std::to_string(fs::file_size(f, x)) + ":" + std::to_string(static_cast<long long>(fs::last_write_time(f, x).time_since_epoch().count())) + "\n"; }
            if (seen == seenRoutes) return;
            seenRoutes = seen; std::vector<nav::Route> routes;
            for (const auto& f : files) { nav::Route r; std::ifstream in(f, std::ios::binary); if (r.Load(in, index)) routes.push_back(std::move(r)); }
            std::sort(routes.begin(), routes.end(), [](const auto& a, const auto& b) { return nav::Normalize(a.name) < nav::Normalize(b.name); });
            Hold h(shared.lock); shared.routes = std::move(routes);
        }
        void Once()
        {
            {
                std::ifstream in(dir / L"qroute-run.txt", std::ios::binary); std::string line, all; std::vector<std::string> names;
                while (std::getline(in, line)) { if (!line.empty() && line.back() == '\r') line.pop_back(); if (!line.empty()) names.push_back(line); all += line + "\n"; }
                if (all != seenRun) { seenRun = all; Hold h(shared.lock); shared.run = std::move(names); }
            }
            Routes();
            if (const auto line = Command(); line != lastCommand)
            {
                lastCommand = line; const auto f = nav::Split(line, '\t');
                if (f.size() >= 3) { Hold h(shared.lock); if (f[1] == "mode") shared.farm = f[2] == "farm"; else if (f[1] == "route") shared.route = f[2]; }
            }
            const auto now = GetTickCount64();
            std::vector<nav::TrailPoint> trail, previous; bool session = false, write = false; std::string status;
            {
                Hold h(shared.lock); status = shared.status;
                if (shared.newSession) { session = write = true; previous.swap(shared.previous); shared.newSession = false; }
                if (shared.trailVersion != wroteTrail && (write || now - trailTime > 2000)) write = true; else write = session;
                if (write) { trail = shared.trail; wroteTrail = shared.trailVersion; trailTime = now; }
            }
            // A session without a walk, like looking at the stash, does not push out the last real one.
            if (session && previous.size() > 2) Save(dir / L"qroute-trail.1.txt", [&](std::ostream& o) { nav::Write(o, previous); });
            if (write) Save(dir / L"qroute-trail.txt", [&](std::ostream& o) { nav::Write(o, trail); });
            if (!status.empty() && (status != lastStatus || now - statusTime > 2000))
            { lastStatus = status; statusTime = now; Save(dir / L"qroute-status.txt", [&](std::ostream& o) { o << "time\t" << _time64(nullptr) << "\n" << status; }); }
        }
    };
}
