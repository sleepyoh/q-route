// Turn the game's navigation data into a coarse map of walkable ground, for real walking distances.
// Usage: walkmap WORLD_MAP OUTPUT < "offset length" of each level's PTHD chunk. Read-only with regard to the game.
// SPDX-License-Identifier: GPL-3.0-only
//
// A PTHD chunk holds 32 m tiles, each a Detour tile cache layer: 128x128 cells with height, area and connections.
// Every 8 m block is split into the pieces of ground that hang together; those are the nodes.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unordered_map>
#include <vector>

constexpr int kSide = 128, kBlock = 32, kCells = kSide * kSide, kMinPiece = 400; // smaller scraps are roofs and ledges
constexpr float kCell = .25f, kClimb = 1.f;
struct Header
{
    uint32_t magic, version; int32_t x, y, layer; float low[3], high[3];
    uint16_t minHeight, maxHeight; uint8_t width, height, bounds[4], pad[2];
};
static_assert(sizeof(Header) == 56);
struct Tile
{
    Header h; const uint8_t *height, *area, *links; float step; std::vector<int> node;
    float Y(int i) const { return h.low[1] + height[i] * step; }
};
struct Node { double x = 0, y = 0, z = 0; int cells = 0, blockX = 0, blockZ = 0; uint16_t mask = 0; };
struct Out { float x, y, z; int32_t blockX, blockZ, piece; uint32_t mask, first; }; // same layout as nav::WalkNode

int main(int argc, char** argv)
{
    if (argc != 3) { fprintf(stderr, "usage: walkmap WORLD_MAP OUTPUT\n"); return 2; }
    const int fd = open(argv[1], O_RDONLY); struct stat st{};
    if (fd < 0 || fstat(fd, &st)) { perror(argv[1]); return 1; }
    const auto* base = static_cast<const uint8_t*>(mmap(nullptr, size_t(st.st_size), PROT_READ, MAP_PRIVATE, fd, 0));
    if (base == MAP_FAILED) { perror("mmap"); return 1; }
    auto bad = [](const char* what) { fprintf(stderr, "walkmap: unexpected navigation data (%s)\n", what); exit(1); };

    std::vector<Tile> tiles; std::unordered_map<int64_t, std::vector<int>> at;
    auto key = [](int x, int y) { return (int64_t(x) << 32) ^ uint32_t(y); };
    size_t offset, length;
    while (scanf("%zu %zu", &offset, &length) == 2)
    {
        if (offset + length > size_t(st.st_size) || length < 24 || memcmp(base + offset, "PTHD\1\0\0\0", 8)) bad("chunk");
        const uint8_t *p = base + offset + 24, *end = base + offset + length;
        while (p < end)
        {
            uint32_t total; if (end - p < 4) bad("tile"); memcpy(&total, p, 4); p += 4;
            if (total > size_t(end - p)) bad("tile size");
            for (const uint8_t* stop = p + total; p < stop;)
            {
                uint32_t size; Header h; if (stop - p < 60) bad("layer"); memcpy(&size, p, 4); p += 4; memcpy(&h, p, sizeof h);
                if (h.magic != 0x44544C52 || h.version != 1 || h.width != kSide || h.height != kSide || size != sizeof h + 3 * kCells || size > size_t(stop - p)) bad("layer header");
                const uint8_t* d = p + sizeof h;
                at[key(h.x, h.y)].push_back(int(tiles.size()));
                tiles.push_back({ h, d, d + kCells, d + 2 * kCells, h.maxHeight > h.minHeight ? (h.high[1] - h.low[1]) / (h.maxHeight - h.minHeight) : .2f, {} });
                p += size;
            }
        }
    }
    if (tiles.empty()) bad("no tiles");

    static const int dx[]{ -1, 0, 1, 0 }, dy[]{ 0, 1, 0, -1 };
    std::vector<Node> nodes; std::vector<int> stack;
    for (auto& t : tiles)
    {
        t.node.assign(kCells, -1);
        for (int start = 0; start < kCells; ++start)
        {
            if (!t.area[start] || t.node[start] >= 0) continue;
            const int id = int(nodes.size()), bx = start % kSide / kBlock, by = start / kSide / kBlock;
            Node n; n.blockX = t.h.x * (kSide / kBlock) + bx; n.blockZ = t.h.y * (kSide / kBlock) + by;
            stack = { start }; t.node[start] = id;
            while (!stack.empty())
            {
                const int i = stack.back(), x = i % kSide, y = i / kSide; stack.pop_back();
                n.x += t.h.x * 32. + (x + .5) * kCell; n.y += t.Y(i); n.z += t.h.y * 32. + (y + .5) * kCell; ++n.cells;
                n.mask |= uint16_t(1 << (y % kBlock / 8 * 4 + x % kBlock / 8)); // which 2 m squares of the block it covers
                for (int d = 0; d < 4; ++d)
                {
                    const int X = x + dx[d], Y = y + dy[d], j = Y * kSide + X;
                    if (!(t.links[i] >> d & 1) || X < 0 || Y < 0 || X >= kSide || Y >= kSide || X / kBlock != bx || Y / kBlock != by) continue;
                    if (t.area[j] && t.node[j] < 0) { t.node[j] = id; stack.push_back(j); }
                }
            }
            n.x /= n.cells; n.y /= n.cells; n.z /= n.cells; nodes.push_back(n);
        }
    }
    std::vector<std::vector<int>> next(nodes.size());
    auto link = [&](std::vector<std::vector<int>>& g, int a, int b) {
        if (a != b && std::find(g[a].begin(), g[a].end(), b) == g[a].end()) { g[a].push_back(b); g[b].push_back(a); } };
    for (const auto& t : tiles)
        for (int i = 0; i < kCells; ++i)
            if (t.area[i])
                for (int d = 0; d < 4; ++d)
                {
                    const int X = i % kSide + dx[d], Y = i / kSide + dy[d];
                    const bool inside = X >= 0 && Y >= 0 && X < kSide && Y < kSide;
                    const int j = (Y + kSide) % kSide * kSide + (X + kSide) % kSide;
                    if (t.links[i] >> d & 1) { if (inside && t.area[j]) link(next, t.node[i], t.node[j]); }
                    else if (t.links[i] >> (d + 4) & 1) // on to another layer or tile
                        if (const auto it = at.find(key(t.h.x + (X < 0 ? -1 : X >= kSide), t.h.y + (Y < 0 ? -1 : Y >= kSide))); it != at.end())
                            for (int o : it->second)
                                if (&tiles[o] != &t && tiles[o].area[j] && std::fabs(tiles[o].Y(j) - t.Y(i)) <= kClimb) link(next, t.node[i], tiles[o].node[j]);
                }
    auto near = next; // cut corners between blocks that touch diagonally, or every route would be a staircase
    for (size_t a = 0; a < nodes.size(); ++a)
        for (int m : next[a]) for (int c : next[m])
            if (c > int(a) && std::abs(nodes[a].blockX - nodes[c].blockX) == 1 && std::abs(nodes[a].blockZ - nodes[c].blockZ) == 1) link(near, int(a), c);

    std::vector<int> order, place(nodes.size(), -1), piece(nodes.size(), -1); int pieces = 0;
    for (size_t s = 0; s < nodes.size(); ++s)
    {
        if (piece[s] != -1) continue;
        std::vector<int> group{ int(s) }; piece[s] = -2; int cells = 0;
        for (size_t k = 0; k < group.size(); ++k) { cells += nodes[group[k]].cells; for (int o : near[group[k]]) if (piece[o] == -1) { piece[o] = -2; group.push_back(o); } }
        if (cells < kMinPiece) continue;
        for (int n : group) { piece[n] = pieces; place[n] = int(order.size()); order.push_back(n); }
        ++pieces;
    }
    std::vector<Out> out; std::vector<uint32_t> edges;
    for (int n : order)
    {
        const auto& a = nodes[n];
        out.push_back({ float(a.x), float(a.y), float(a.z), a.blockX, a.blockZ, piece[n], a.mask, uint32_t(edges.size()) });
        for (int o : near[n]) edges.push_back(uint32_t(place[o]));
    }
    FILE* f = fopen(argv[2], "wb"); if (!f) { perror(argv[2]); return 1; }
    const uint32_t head[4]{ 0x4B4C4157, 1, uint32_t(out.size()), uint32_t(edges.size()) }; // "WALK"
    bool ok = fwrite(head, sizeof head, 1, f) == 1 && fwrite(out.data(), sizeof(Out), out.size(), f) == out.size() && fwrite(edges.data(), 4, edges.size(), f) == edges.size();
    ok = !fclose(f) && ok;
    if (!ok) { fprintf(stderr, "walkmap: could not write %s\n", argv[2]); return 1; }
    printf("walking map: %zu tiles, %zu nodes in %d pieces\n", tiles.size(), out.size(), pieces);
}
