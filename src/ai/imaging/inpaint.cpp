#include <cutpro/ai/imaging/inpaint.h>

#include <array>
#include <cmath>
#include <cstring>
#include <limits>

namespace cutpro::ai {

namespace {

constexpr int kReach = 3; // 7 x 7 patches
constexpr int kStrips = 12; // Fixed, so the result does not depend on the number of cores

struct Spot {
    std::int16_t x = 0;
    std::int16_t y = 0;
};

// One size of the area that is worked on
struct Level {
    int w = 0;
    int h = 0;
    std::vector<std::array<float, 3>> color;
    std::vector<std::uint8_t> hole;   // To be filled
    std::vector<std::uint8_t> target; // Its patch touches the hole
    std::vector<std::uint8_t> source; // Its patch is complete and known

    [[nodiscard]] std::size_t at(int x, int y) const noexcept {
        return static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x);
    }
};

class Random {
public:
    explicit Random(std::uint64_t seed) : state_(seed * 0x9E3779B97F4A7C15ULL + 0x1234567ULL) {}
    [[nodiscard]] int below(int n) noexcept {
        state_ ^= state_ << 13U;
        state_ ^= state_ >> 7U;
        state_ ^= state_ << 17U;
        return static_cast<int>((state_ >> 16U) % static_cast<std::uint64_t>(std::max(1, n)));
    }

private:
    std::uint64_t state_;
};

void markPatches(Level& l) {
    const auto spread = [&l](std::vector<std::uint8_t>& out) {
        std::vector<std::uint8_t> rows(l.hole.size());
        for (int y = 0; y < l.h; ++y) {
            for (int x = 0; x < l.w; ++x) {
                std::uint8_t any = 0;
                for (int d = -kReach; d <= kReach; ++d) {
                    if (x + d >= 0 && x + d < l.w) any |= l.hole[l.at(x + d, y)];
                }
                rows[l.at(x, y)] = any;
            }
        }
        out.assign(l.hole.size(), 0);
        for (int y = 0; y < l.h; ++y) {
            for (int d = -kReach; d <= kReach; ++d) {
                if (y + d < 0 || y + d >= l.h) continue;
                for (int x = 0; x < l.w; ++x) out[l.at(x, y)] |= rows[l.at(x, y + d)];
            }
        }
    };
    spread(l.target);
    l.source.assign(l.hole.size(), 0);
    for (int y = kReach; y < l.h - kReach; ++y) {
        for (int x = kReach; x < l.w - kReach; ++x) l.source[l.at(x, y)] = l.target[l.at(x, y)] ? 0 : 1;
    }
}

[[nodiscard]] Level halved(const Level& in) {
    Level out;
    out.w = (in.w + 1) / 2;
    out.h = (in.h + 1) / 2;
    out.color.resize(static_cast<std::size_t>(out.w) * static_cast<std::size_t>(out.h));
    out.hole.assign(out.color.size(), 0);
    for (int y = 0; y < out.h; ++y) {
        for (int x = 0; x < out.w; ++x) {
            std::array<float, 3> sum{};
            float n = 0.0f;
            for (int dy = 0; dy < 2; ++dy) {
                for (int dx = 0; dx < 2; ++dx) {
                    const std::size_t i = in.at(std::min(in.w - 1, 2 * x + dx), std::min(in.h - 1, 2 * y + dy));
                    if (in.hole[i]) {
                        out.hole[out.at(x, y)] = 1;
                    } else {
                        for (std::size_t c = 0; c < 3; ++c) sum[c] += in.color[i][c];
                        n += 1.0f;
                    }
                }
            }
            for (std::size_t c = 0; c < 3; ++c) out.color[out.at(x, y)][c] = n > 0.0f ? sum[c] / n : 0.0f;
        }
    }
    markPatches(out);
    return out;
}

// First guess: the known colours grow into the hole
void growInto(Level& l) {
    std::vector<std::uint8_t> open = l.hole;
    for (bool left = true; left;) {
        left = false;
        std::vector<std::uint8_t> next = open;
        for (int y = 0; y < l.h; ++y) {
            for (int x = 0; x < l.w; ++x) {
                if (!open[l.at(x, y)]) continue;
                std::array<float, 3> sum{};
                float n = 0.0f;
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        if (x + dx < 0 || y + dy < 0 || x + dx >= l.w || y + dy >= l.h || open[l.at(x + dx, y + dy)]) continue;
                        for (std::size_t c = 0; c < 3; ++c) sum[c] += l.color[l.at(x + dx, y + dy)][c];
                        n += 1.0f;
                    }
                }
                if (n > 0.0f) {
                    for (std::size_t c = 0; c < 3; ++c) l.color[l.at(x, y)][c] = sum[c] / n;
                    next[l.at(x, y)] = 0;
                    left = true;
                }
            }
        }
        open.swap(next);
    }
}

class Filler {
public:
    Filler(Level& level, std::vector<Spot>& match, std::uint64_t seed) : l_(level), match_(match), seed_(seed), cost_(level.color.size()) {}

    [[nodiscard]] float distance(int tx, int ty, int sx, int sy, float limit) const noexcept {
        float sum = 0.0f;
        int n = 0;
        for (int dy = -kReach; dy <= kReach; ++dy) {
            if (ty + dy < 0 || ty + dy >= l_.h) continue;
            const int from = std::max(-kReach, -tx);
            const int to = std::min(kReach, l_.w - 1 - tx);
            const std::array<float, 3>* a = &l_.color[l_.at(tx + from, ty + dy)];
            const std::array<float, 3>* b = &l_.color[l_.at(sx + from, sy + dy)];
            for (int dx = from; dx <= to; ++dx, ++a, ++b) {
                const float r = (*a)[0] - (*b)[0];
                const float g = (*a)[1] - (*b)[1];
                const float c = (*a)[2] - (*b)[2];
                sum += r * r + g * g + c * c;
            }
            n += to - from + 1;
            const float patchArea = static_cast<float>((2 * kReach + 1) * (2 * kReach + 1));
            if (limit < std::numeric_limits<float>::max() / patchArea && sum > limit * patchArea) {
                return std::numeric_limits<float>::max();
            }
        }
        return sum / static_cast<float>(n);
    }

    void search(int passes, std::stop_token stop) {
        for (int pass = 0; pass < passes && !stop.stop_requested(); ++pass) {
            const std::vector<Spot> before = match_; // What the neighbouring strips had
            parallelFor(kStrips, [&](int first, int last) {
                for (int s = first; s < last; ++s) {
                    searchStrip(l_.h * s / kStrips, l_.h * (s + 1) / kStrips, before, pass, static_cast<std::uint64_t>(s));
                }
            });
        }
    }

    void measure() {
        parallelFor(l_.h, [&](int y0, int y1) {
            for (int y = y0; y < y1; ++y) {
                for (int x = 0; x < l_.w; ++x) {
                    const std::size_t i = l_.at(x, y);
                    if (l_.target[i]) cost_[i] = distance(x, y, match_[i].x, match_[i].y, std::numeric_limits<float>::max());
                }
            }
        });
    }

    // Every pixel of the hole becomes the average of what the patches over it suggest; patches that
    // match well count more. `sharp` lets the best ones decide nearly alone.
    void vote(bool sharp) {
        std::vector<float> all;
        for (std::size_t i = 0; i < cost_.size(); ++i) {
            if (l_.target[i]) all.push_back(cost_[i]);
        }
        if (all.empty()) return;
        const auto mid = all.begin() + static_cast<std::ptrdiff_t>(all.size() * 3 / 4);
        std::nth_element(all.begin(), mid, all.end());
        const float sigma = std::max(*mid, 1e-5f) * (sharp ? 0.25f : 1.0f);
        std::vector<std::array<float, 3>> next = l_.color;
        parallelFor(l_.h, [&](int y0, int y1) {
            for (int y = y0; y < y1; ++y) {
                for (int x = 0; x < l_.w; ++x) {
                    if (!l_.hole[l_.at(x, y)]) continue;
                    float best = std::numeric_limits<float>::max();
                    eachPatch(x, y, [&](std::size_t i, const std::array<float, 3>&, float) { best = std::min(best, cost_[i]); });
                    std::array<float, 3> sum{};
                    float total = 0.0f;
                    eachPatch(x, y, [&](std::size_t i, const std::array<float, 3>& color, float near) {
                        const float w = near * std::exp(-(cost_[i] - best) / sigma);
                        for (std::size_t c = 0; c < 3; ++c) sum[c] += w * color[c];
                        total += w;
                    });
                    if (total > 0.0f) {
                        for (std::size_t c = 0; c < 3; ++c) next[l_.at(x, y)][c] = sum[c] / total;
                    }
                }
            }
        });
        l_.color.swap(next);
    }

private:
    template <typename Visit>
    void eachPatch(int x, int y, Visit visit) const {
        for (int dy = -kReach; dy <= kReach; ++dy) {
            for (int dx = -kReach; dx <= kReach; ++dx) {
                const int px = x + dx;
                const int py = y + dy;
                if (px < 0 || py < 0 || px >= l_.w || py >= l_.h) continue;
                const std::size_t i = l_.at(px, py);
                const float near = 1.0f / static_cast<float>(1 + dx * dx + dy * dy);
                visit(i, l_.color[l_.at(match_[i].x - dx, match_[i].y - dy)], near);
            }
        }
    }

    void searchStrip(int y0, int y1, const std::vector<Spot>& before, int pass, std::uint64_t strip) {
        Random random(seed_ * 1000003ULL + static_cast<std::uint64_t>(pass) * 1009ULL + strip);
        const bool back = pass % 2 == 1;
        const int step = back ? -1 : 1;
        for (int row = 0; row < y1 - y0; ++row) {
            const int y = back ? y1 - 1 - row : y0 + row;
            for (int col = 0; col < l_.w; ++col) {
                const int x = back ? l_.w - 1 - col : col;
                const std::size_t i = l_.at(x, y);
                if (!l_.target[i]) continue;
                Spot best = match_[i];
                float cost = distance(x, y, best.x, best.y, std::numeric_limits<float>::max());
                const auto consider = [&](int sx, int sy) {
                    if (sx < 0 || sy < 0 || sx >= l_.w || sy >= l_.h || !l_.source[l_.at(sx, sy)]) return;
                    const float d = distance(x, y, sx, sy, cost);
                    if (d < cost) {
                        cost = d;
                        best = Spot{static_cast<std::int16_t>(sx), static_cast<std::int16_t>(sy)};
                    }
                };
                const int nx = x - step;
                const int ny = y - step;
                if (nx >= 0 && nx < l_.w && l_.target[l_.at(nx, y)]) {
                    const Spot m = match_[l_.at(nx, y)];
                    consider(m.x + step, m.y);
                }
                if (ny >= 0 && ny < l_.h && l_.target[l_.at(x, ny)]) {
                    const Spot m = ny >= y0 && ny < y1 ? match_[l_.at(x, ny)] : before[l_.at(x, ny)];
                    consider(m.x, m.y + step);
                }
                for (int radius = std::max(l_.w, l_.h); radius >= 1; radius /= 2) {
                    consider(best.x + random.below(2 * radius + 1) - radius, best.y + random.below(2 * radius + 1) - radius);
                }
                match_[i] = best;
                cost_[i] = cost;
            }
        }
    }

    Level& l_;
    std::vector<Spot>& match_;
    std::uint64_t seed_;
    std::vector<float> cost_;
};

[[nodiscard]] std::vector<Spot> sourceList(const Level& l) {
    std::vector<Spot> out;
    for (int y = 0; y < l.h; ++y) {
        for (int x = 0; x < l.w; ++x) {
            if (l.source[l.at(x, y)]) out.push_back(Spot{static_cast<std::int16_t>(x), static_cast<std::int16_t>(y)});
        }
    }
    return out;
}

} // namespace

Plane strokeMask(const std::vector<core::ImageStroke>& strokes, int width, int height) {
    Plane mask(width, height);
    const auto side = static_cast<float>(std::max(width, height));
    for (const core::ImageStroke& s : strokes) {
        const float r = std::max(0.75f, s.radius * side);
        for (std::size_t i = 0; i < s.points.size(); ++i) {
            const core::Vec2 a = s.points[i == 0 ? 0 : i - 1];
            const core::Vec2 b = s.points[i];
            const float ax = a.x * static_cast<float>(width) - 0.5f;
            const float ay = a.y * static_cast<float>(height) - 0.5f;
            const float bx = b.x * static_cast<float>(width) - 0.5f;
            const float by = b.y * static_cast<float>(height) - 0.5f;
            const float dx = bx - ax;
            const float dy = by - ay;
            const float length = dx * dx + dy * dy;
            const int x0 = std::max(0, static_cast<int>(std::floor(std::min(ax, bx) - r)));
            const int x1 = std::min(width - 1, static_cast<int>(std::ceil(std::max(ax, bx) + r)));
            const int y0 = std::max(0, static_cast<int>(std::floor(std::min(ay, by) - r)));
            const int y1 = std::min(height - 1, static_cast<int>(std::ceil(std::max(ay, by) + r)));
            for (int y = y0; y <= y1; ++y) {
                for (int x = x0; x <= x1; ++x) {
                    const float px = static_cast<float>(x) - ax;
                    const float py = static_cast<float>(y) - ay;
                    const float t = length > 0.0f ? std::clamp((px * dx + py * dy) / length, 0.0f, 1.0f) : 0.0f;
                    const float ox = px - t * dx;
                    const float oy = py - t * dy;
                    if (ox * ox + oy * oy <= r * r) mask.at(x, y) = 1.0f;
                }
            }
        }
    }
    return mask;
}

void addRectToMask(Plane& mask, const PictureRect& rect) {
    for (int y = std::max(0, rect.y); y < std::min(mask.height, rect.y + rect.height); ++y) {
        for (int x = std::max(0, rect.x); x < std::min(mask.width, rect.x + rect.width); ++x) mask.at(x, y) = 1.0f;
    }
}

core::Result<void> removeArea(Picture& picture, const Plane& mask, std::stop_token stop, const PictureProgress& onProgress) {
    if (const auto ok = checkPicture(picture); !ok) return core::Err(ok.error().code, ok.error().message);
    const int w = static_cast<int>(picture.width);
    const int h = static_cast<int>(picture.height);
    if (mask.width != w || mask.height != h) {
        return core::Err(core::ErrorCode::InvalidArgument, "The mask does not have the size of the picture");
    }
    int x0 = w;
    int y0 = h;
    int x1 = -1;
    int y1 = -1;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            if (mask.at(x, y) > 0.5f) {
                x0 = std::min(x0, x);
                x1 = std::max(x1, x);
                y0 = std::min(y0, y);
                y1 = std::max(y1, y);
            }
        }
    }
    if (x1 < 0) {
        return core::Result<void>::ok();
    }

    // The surroundings of the hole hold what can be copied
    const int margin = std::max({x1 - x0 + 1, y1 - y0 + 1, std::max(w, h) / 6, 64});
    const PictureRect area{std::max(0, x0 - margin), std::max(0, y0 - margin), 0, 0};
    const int aw = std::min(w, x1 + 1 + margin) - area.x;
    const int ah = std::min(h, y1 + 1 + margin) - area.y;

    std::vector<Level> levels(1);
    {
        Level& full = levels[0];
        full.w = aw;
        full.h = ah;
        full.color.resize(static_cast<std::size_t>(aw) * static_cast<std::size_t>(ah));
        full.hole.assign(full.color.size(), 0);
        for (int y = 0; y < ah; ++y) {
            const std::uint8_t* src = picture.row(static_cast<std::uint32_t>(area.y + y)) + static_cast<std::size_t>(area.x) * 4U;
            for (int x = 0; x < aw; ++x, src += 4) {
                const std::size_t i = full.at(x, y);
                full.hole[i] = mask.at(area.x + x, area.y + y) > 0.5f ? 1 : 0;
                full.color[i] = {static_cast<float>(src[0]) / 255.0f, static_cast<float>(src[1]) / 255.0f, static_cast<float>(src[2]) / 255.0f};
            }
        }
        markPatches(full);
    }
    if (sourceList(levels[0]).empty()) {
        return core::Err(core::ErrorCode::InvalidArgument, "Leave more of the picture unpainted; there is nothing to fill the area with");
    }
    while (levels.size() < 10 && std::min(levels.back().w, levels.back().h) >= 2 * (6 * kReach)) {
        Level next = halved(levels.back());
        if (sourceList(next).size() < 40) break;
        levels.push_back(std::move(next));
    }

    // Work grows with the number of pixels, so the largest sizes get the fewest rounds
    std::vector<Spot> match;
    double done = 0.0;
    double total = 0.0;
    for (const Level& l : levels) total += static_cast<double>(l.color.size());
    for (std::size_t n = levels.size(); n-- > 0;) {
        Level& l = levels[n];
        const std::vector<Spot> sources = sourceList(l);
        const bool coarsest = n + 1 == levels.size();
        std::vector<Spot> next(l.color.size());
        Random random(n + 17U);
        if (coarsest) {
            growInto(l);
        }
        for (int y = 0; y < l.h; ++y) {
            for (int x = 0; x < l.w; ++x) {
                const std::size_t i = l.at(x, y);
                if (!l.target[i]) continue;
                Spot s = sources[static_cast<std::size_t>(random.below(static_cast<int>(sources.size())))];
                if (!coarsest) {
                    const Level& small = levels[n + 1];
                    const int cx = std::min(x / 2, small.w - 1);
                    const int cy = std::min(y / 2, small.h - 1);
                    if (small.target[small.at(cx, cy)]) {
                        const Spot m = match[small.at(cx, cy)];
                        const int sx = m.x * 2 + x % 2;
                        const int sy = m.y * 2 + y % 2;
                        if (sx < l.w && sy < l.h && l.source[l.at(sx, sy)]) {
                            s = Spot{static_cast<std::int16_t>(sx), static_cast<std::int16_t>(sy)};
                        }
                    }
                }
                next[i] = s;
            }
        }
        match.swap(next);
        Filler filler(l, match, n + 1U);
        if (!coarsest) {
            // The colours come from the smaller size, the detail from the patches found there
            const Level& small = levels[n + 1];
            for (int y = 0; y < l.h; ++y) {
                for (int x = 0; x < l.w; ++x) {
                    if (l.hole[l.at(x, y)]) l.color[l.at(x, y)] = small.color[small.at(std::min(x / 2, small.w - 1), std::min(y / 2, small.h - 1))];
                }
            }
            filler.measure();
            filler.vote(false);
        }
        const std::size_t size = l.color.size();
        const int rounds = size < 20000 ? 14 : size < 100000 ? 6 : size < 500000 ? 3 : 1;
        for (int r = 0; r < rounds && !stop.stop_requested(); ++r) {
            filler.search(size < 500000 ? 3 : 2, stop);
            filler.vote(r + 1 == rounds);
        }
        if (stop.stop_requested()) {
            return core::Err(core::ErrorCode::Cancelled, "Removal cancelled");
        }
        done += static_cast<double>(size);
        if (onProgress) onProgress(done / total);
        if (n + 1 < levels.size()) {
            levels.pop_back();
        }
    }

    const Level& full = levels[0];
    for (int y = 0; y < ah; ++y) {
        std::uint8_t* dst = picture.row(static_cast<std::uint32_t>(area.y + y)) + static_cast<std::size_t>(area.x) * 4U;
        for (int x = 0; x < aw; ++x, dst += 4) {
            const std::size_t i = full.at(x, y);
            if (!full.hole[i]) continue;
            for (std::size_t c = 0; c < 3; ++c) {
                dst[c] = static_cast<std::uint8_t>(std::clamp(full.color[i][c], 0.0f, 1.0f) * 255.0f + 0.5f);
            }
        }
    }
    return core::Result<void>::ok();
}

} // namespace cutpro::ai
