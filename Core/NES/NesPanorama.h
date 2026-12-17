#pragma once
#include "PanoramaSize.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace NesPanorama {
// Single libretro console. Only the side pixels are cached.
struct Frame {
    int side = 0, canvas = 0;
    uint16_t edges[240][304] = {};

    // Track the end of a vertical pan for the twelve-frame fade.
    struct Strip {
        int x = -1, y = -1, travel = 0;
        // Reintroduce verified scenery over twelve frames after a vertical pan.
        static constexpr int Fade = 12;
        int age = Fade;
        bool held = false;
        uint8_t anchors[4] = {};
        bool Update(int px, int py) {
            int dy = py - y;
            if(dy > 120) dy -= 240;
            if(dy < -120) dy += 240;
            int dx = px - x;
            if(dx > 128) dx -= 256;
            if(dx < -128) dx += 256;
            if(x < 0 || dy || dx < -16 || dx > 16) age = Fade;
            else if(held && dx) {
                age = 0;
            } else if(age < Fade) {
                ++age;
            }
            if(x != px || y < 0 || dy > 16 || dy < -16) travel = 0;
            else if(dy) {
                if((dy < 0) != (travel < 0)) travel = 0;
                if(travel > -240 && travel < 240) travel += dy;
            }
            x = px;
            y = py;
            return !dy && (travel >= 64 || travel <= -64);
        }
    } lines[240];

    // The extra field is 24 pixels wider on each side than the output.
    // Only a contiguous run of previously visible, still matching pixels
    // can request an outward move. A jump, split or vertical pan invalidates it.
    static constexpr int Pad = 24;
    int shift = 0, lastStep = 0, coverage[4] = {};
    struct Witness {
        uint32_t seen[512] = {};
        int left = 0, right = 0, extent[2] = {};
        unsigned inset = 0;
        int origin = -1, height = -1, motion = 0;
        void Reset() {
            left = right = extent[0] = extent[1] = 0;
            origin = height = -1;
            motion = 0;
        }
        void Move(int x, int y, int span) {
            int d = x - origin;
            if(d > 256) d -= 512;
            if(d < -256) d += 512;
            if(origin < 0 || y != height || d < -8 || d > 8) {
                left = right = d = 0;
            }
            origin = x;
            height = y;
            motion = d;
            left = left + d < 0 ? 0 : left + d > span ? span : left + d;
            right = right - d < 0 ? 0 : right - d > span ? span : right - d;
            extent[0] = left;
            extent[1] = right;
        }
    } witness[240];

    // Require a full-height match. The central picture stays intact even
    // when evidence is lost. Return toward center by at most one pixel/frame.
    void FrameView() {
        int l = side + Pad, r = l, moving = 0, active = 0;
        for(const auto& w : witness) {
            if(w.origin < 0) continue;
            ++active;
            if(w.extent[0] < l) l = w.extent[0];
            if(w.extent[1] < r) r = w.extent[1];
            moving += w.motion != 0;
        }
        if(active < 216) l = r = 0;
        int target = 0;
        if(moving >= 216) {
            if(l > side && r < side) target = l - side < side - r ? l - side : side - r;
            if(r > side && l < side) target = -(r - side < side - l ? r - side : side - l);
        }
        const int limit = side < Pad ? side : Pad;
        if(target > limit) target = limit;
        if(target < -limit) target = -limit;
        int step = (target > shift) - (target < shift);
        // Insert a stationary frame before changing direction.
        if(step * lastStep < 0) step = 0;
        shift += step;
        lastStep = step;
        coverage[0] = l;
        coverage[1] = r;
        coverage[2] = (l < side ? l : side) + (r < side ? r : side);
        coverage[3] = (l < side+shift ? l : side+shift) + (r < side-shift ? r : side-shift);
    }

    // The NES gives us no positions for absent sprites or negative X.
    // Extend only live foreground rows crossing x=255, and only dots
    // previously won by that same pattern inside the native image.
    struct SpriteRow {
        uint32_t source;
        uint16_t address;
        uint8_t memoryType;
        uint8_t x, attr, lo, hi, seen, clipped;
        uint8_t top, heightMask, owner;
        bool SamePattern(const SpriteRow& other) const {
            return source == other.source && memoryType == other.memoryType &&
                   address == other.address && attr == other.attr && heightMask == other.heightMask &&
                   lo == other.lo && hi == other.hi;
        }
        uint8_t ink(int bit) const {
            return ((lo >> (7-bit)) & 1) | (((hi >> (7-bit)) & 1) << 1);
        }
    };
    struct SpriteEdge {
        SpriteRow live[8], previous[8];
        uint8_t active, history; // one past the highest occupied slot
        void Begin() {
            // Empty lines expire immediately, without copying two empty arrays.
            history = active;
            if(active) {
                std::memcpy(previous, live, active * sizeof(SpriteRow));
                std::memset(live, 0, active * sizeof(SpriteRow));
                active = 0;
            }
        }
        // Only one copy may account for a row. Match the same part of
        // the sprite in the immediately preceding frame, not the same
        // screen y. Never project the position of an absent sprite.
        static constexpr int MaxRise = 3;
        const SpriteRow* Match(const SpriteRow& row, int y) const {
            if(row.source == UINT32_MAX) return nullptr;
            const SpriteRow* match = nullptr;
            for(int d = std::max(-MaxRise, 1-y); d <= std::min(MaxRise, 239-y); ++d) {
                const auto& line = this[d];
                const int top = row.top + d;
                for(unsigned i = 0; i < line.history; ++i) {
                    const auto& old = line.previous[i];
                    if(!old.seen || old.top != top || row.x - old.x > 8 ||
                       !row.SamePattern(old)) continue;
                    if(row.x < old.x && (!old.clipped || !(old.seen & row.seen))) continue;
                    // A change of scanline needs evidence of the same
                    // primary OAM entry and a shared native winning dot.
                    if(d && (row.owner >= 64 || old.owner != row.owner ||
                             !(old.seen & row.seen))) continue;
                    if(match) return nullptr;
                    match = &old;
                }
            }
            if(!match) return nullptr;
            for(int d = std::max(-MaxRise, 1-y); d <= std::min(MaxRise, 239-y); ++d) {
                const auto& line = this[d];
                for(unsigned i = 0; i < line.active; ++i) {
                    const auto& other = line.live[i];
                    if(&other != &row && other.top == row.top + d &&
                       other.x + 8 >= match->x && other.x <= match->x + 8 &&
                       row.SamePattern(other)) return nullptr;
                }
            }
            return match;
        }
        void Paint(uint32_t* native, int room, int y) {
            if(!active || !y || !room) return;
            unsigned occupied = 0;
            for(unsigned slot = 0; slot < active; ++slot) {
                auto& row = live[slot];
                if(row.x < 249) continue;
                unsigned blocked = occupied;
                for(int i = 256-row.x; i < 8; ++i)
                    if(row.ink(i)) occupied |= 1u << (row.x+i-256);
                if(!row.seen || (row.attr & 0x20)) continue;
                const SpriteRow* match = Match(row, y);
                if(!match) continue;
                // Sample this frame's actual native output. Never reuse a
                // cached color or expose a color absent from this live row.
                for(int i = 256-row.x; i < 8; ++i) {
                    int dx = row.x+i-256;
                    if(dx >= room || (blocked & (1u << dx)) ||
                       !((match->seen | match->clipped) & (1u << i))) continue;
                    for(int j = 0; row.x+j < 256; ++j) {
                        if((row.seen & (1u << j)) && row.ink(i) == row.ink(j)) {
                            native[256+dx] = native[row.x+j];
                            row.clipped |= 1u << i;
                            break;
                        }
                    }
                }
            }
        }
    } sprites[240] = {};

    // Evaluation order in secondary OAM can vary between rows.
    uint8_t owners[8] = {};

    void VisibleDot(unsigned y, unsigned slot, unsigned x) {
        if(y >= 240 || slot >= 8) return;
        auto& row = sprites[y].live[slot];
        if(x - row.x < 8) row.seen |= 1u << (x - row.x);
    }

    void ResetHistory() {
        std::memset(sprites, 0, sizeof sprites);
        std::memset(owners, 0xff, sizeof owners);
        shift = lastStep = 0;
        for(auto& w : witness) w.Reset();
        for(auto& line : lines) line = Strip{};
    }

    void Configure(int margin) {
        if(margin < 0 || margin > MaxCanvas / 2 - 128) margin = 0;
        // Addressable background covers at most two 256-pixel pages.
        canvas = margin;
        if(margin > 128) margin = 128;
        if(side != margin) {
            side = margin;
            ResetHistory();
            std::memset(edges, 0xff, sizeof edges);
        }
    }

    template<class Read>
    void Line(int y, unsigned v, unsigned fineX, unsigned pattern,
              bool enabled, const uint8_t* pal, unsigned mask,
              unsigned emphasis, Read peek, unsigned hidden = 0) {
        if(side && y >= -1 && y < 239) {
            sprites[y+1].Begin();
            std::memset(owners, 0xff, sizeof owners);
        }
        if(!side || y < 0 || y >= 240) return;
        const int span = side + Pad;
        auto& proof = witness[y];
        Strip& line = lines[y];
        if(!enabled) {
            line = Strip{};
            proof.Reset();
            // Reset() sets both drawable extents to zero.
            return;
        }
        // At dot zero v already includes two prefetches at dots 328 and 336.
        unsigned start = ((v & 31) | ((v >> 5) & 32)) * 8 + (fineX & 7) + 512 - 16;
        unsigned row = (v >> 5) & 31;
        // Ignore nametable bank swaps at a seam. A new local position,
        // forced blank or unrelated background makes live tiles authoritative.
        bool hold = line.Update(start & 255, row * 8 + ((v >> 12) & 7));
        int changed = 0;
        for(int i = 0; i < 4; ++i) {
            unsigned sx = start + 32 + i * 64;
            unsigned base = 0x2000 | (v & 0x800) | ((sx & 256) << 2);
            uint8_t id = peek(base + row * 32 + ((sx >> 3) & 31));
            changed += line.anchors[i] != id;
            line.anchors[i] = id;
        }
        if(hold && changed >= 3) {
            hold = false;
            line.travel = 0;
        }
        // A page flip can leave coarse and fine Y unchanged.
        const int pageY = (v & 0x800) ? 256 : 0;
        // Never certify the PPU-masked left column. Wait for visible
        // background to travel past the inset before extending this edge.
        if(proof.inset != hidden) { proof.Reset(); proof.inset = hidden; }
        proof.Move(start & 511, pageY + row * 8 + ((v >> 12) & 7), span + int(hidden));
        proof.extent[0] = std::max(0, proof.left - int(hidden));
        proof.extent[1] = std::min(span, proof.right);
        if(hold)
            proof.left = proof.right = proof.extent[0] = proof.extent[1] = 0;
        line.held = hold;
        // Compare tile identity, palette selection and both pattern bytes,
        // excluding sprites. Record only pixels inside the native edges.
        auto signature = [](unsigned id, unsigned bank, unsigned lo, unsigned hi) {
            return id | (bank << 8) | (lo << 10) | (hi << 18);
        };
        for(unsigned offset : {hidden, 248u}) {
            unsigned x = start + offset;
            for(int left = 8; left > 0;) {
                unsigned col = (x >> 3) & 31;
                unsigned nt = 0x2000 | (v & 0x800) | ((x & 256) << 2);
                unsigned tile = peek(nt + row * 32 + col);
                unsigned attr = peek(nt + 960 + (row >> 2) * 8 + (col >> 2));
                unsigned bank = (attr >> ((row & 2) * 2 + (col & 2))) & 3;
                unsigned addr = (pattern & 0x1000) + 16 * tile + ((v >> 12) & 7);
                auto key = signature(tile, bank, peek(addr), peek(addr+8));
                do {
                    proof.seen[x++ & 511] = key;
                    --left;
                } while(left && (x & 7));
            }
        }
        // Decode only pixels for which this row has native history.
        for(int half = 0; half < 2; ++half) {
            const int count = proof.extent[half];
            if(!count) continue;
            unsigned x = half ? start + 256 : start - count;
            auto dst = edges[y] + span - (half ? 0 : count);
            for(int left = count; left > 0;) {
                unsigned col = (x >> 3) & 31;
                unsigned nt = 0x2000 | (v & 0x800) | ((x & 256) << 2);
                unsigned tile = peek(nt + row * 32 + col);
                unsigned attr = peek(nt + 960 + (row >> 2) * 8 + (col >> 2));
                unsigned bank = (attr >> ((row & 2) * 2 + (col & 2))) & 3;
                unsigned addr = (pattern & 0x1000) + 16 * tile + ((v >> 12) & 7);
                unsigned lo = peek(addr), hi = peek(addr + 8);
                do {
                    int beyond = half ? count - left : left - 1;
                    if(beyond < proof.extent[half] && proof.seen[x & 511] != signature(tile, bank, lo, hi))
                        proof.extent[half] = beyond;
                    unsigned shift = 7 - (x & 7);
                    unsigned pixel = ((lo >> shift) & 1) | (((hi >> shift) & 1) << 1);
                    *dst++ = (pal[pixel ? bank * 4 + pixel : 0] & mask & 63) | (emphasis & 448);
                    ++x;
                    --left;
                } while(left && (x & 7));
            }
        }
    }

    bool Compose(const uint32_t* src, unsigned w, unsigned h, const uint32_t* palette,
                 std::vector<uint32_t>& out, uint32_t& width) {
        if(!side || !src || !palette || w != 256 || h != 240) return false;
        FrameView();
        const int span = side + Pad, origin = side + shift;
        width = 256 + 2 * canvas;
        // Fill only the margins. The native 256x240 image (including the HUD)
        // is copied once, byte-for-byte, without scaling or clipping.
        out.resize(width * 240);
        for(int y = 0; y < 240; ++y) {
            // Use conservative full-height coverage only for camera placement.
            // A fixed HUD strip must not blank independently verified rows.
            const auto& extent = witness[y].extent;
            const int left = extent[0] < origin ? extent[0] : origin;
            const int right = extent[1] < 2*side-origin ? extent[1] : 2*side-origin;
            auto row = out.data() + y * width;
            auto native = row + canvas + shift;
            std::fill(row, native, 0xff000000u);
            std::fill(native + 256, row + width, 0xff000000u);
            std::memcpy(native, src + y * 256, 256 * sizeof(*src));
            for(int dx = -left; dx < right; ++dx) {
                unsigned c = edges[y][span + dx];
                if(c >= 512) continue;
                uint32_t color = palette[c];
                int age = lines[y].age;
                if(age < Strip::Fade) {
                    // Unverified old tiles must never be used as a fill source.
                    uint32_t live = color;
                    color = 0;
                    for(int bit = 0; bit < 24; bit += 8)
                        color |= ((((live >> bit) & 255) * age + Strip::Fade/2) / Strip::Fade) << bit;
                }
                native[dx < 0 ? dx : 256 + dx] = color | 0xff000000u;
            }
            sprites[y].Paint(native, canvas - shift, y);
        }
        return true;
    }
};
inline Frame& Current() {
    static Frame frame;
    return frame;
}
}
