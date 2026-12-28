// SPDX-License-Identifier: GPL-3.0-or-later
#include <image_analysis.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <queue>
#include <stdexcept>
#include <string>

namespace freej_image {

void check_size(int width, int height) {
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384 ||
        width * height > 4096 * 2160)
        throw std::invalid_argument("image analysis requires 1..16384 per side and at most 4096*2160 pixels");
}

namespace {

// Otsu split of visible pixels. The threshold is the first light value.
// A constant field has no foreground unless the script explicitly chooses one.
int split(const Image &image, const Bytes &luma) {
    std::array<int, 256> histogram{};
    double sum = 0;
    int count = 0;
    for (std::size_t i = 0; i < luma.size(); ++i) {
        if (!image.pixels[4*i+3]) continue;
        ++histogram[luma[i]];
        sum += luma[i];
        ++count;
    }
    int low = 0, result = -1;
    double lowSum = 0, best = 0;
    for (int v = 0; v < 255; ++v) {
        low += histogram[v];
        lowSum += histogram[v] * double(v);
        if (!low || low == count) continue;
        double delta = lowSum / low - (sum - lowSum) / (count - low);
        double variance = double(low) * (count - low) * delta * delta;
        if (variance > best) {
            best = variance;
            result = v + 1;
        }
    }
    return result;
}

// Alpha-weight RGB before differentiating. Transparent RGB never generates
// phantom features. Include alpha itself so black silhouettes remain visible.
void gradients(const Image &image, Analysis &out) {
    int w = image.width, h = image.height, n = w*h;
    Bytes visible(image.pixels);
    out.luma.resize(n);
    for (int i = 0; i < n; ++i) {
        auto *p = visible.data() + 4*i;
        for (int c = 0; c < 3; ++c) p[c] = (p[c] * p[3] + 127) / 255;
        out.luma[i] = (54*p[0] + 183*p[1] + 19*p[2] + 128) >> 8;
    }
    out.gx.resize(n);
    out.gy.resize(n);
    out.strength.resize(n);
    out.contrast.resize(n);
    for (int y = 0; y < h; ++y) {
        int up = y ? -w : 0, down = y+1 < h ? w : 0;
        for (int x = 0; x < w; ++x) {
            int i = y*w+x, left = x ? -1 : 0, right = x+1 < w ? 1 : 0;
            int best = 0, contrast = 0;
            for (int c = 0; c < 4; ++c) {
                auto p = [&](int offset) { return int(visible[4*(i+offset)+c]); };
                int a = p(up+left), b = p(up), d = p(up+right);
                int e = p(left), f = p(0), g = p(right);
                int j = p(down+left), k = p(down), l = p(down+right);
                auto range = std::minmax({a,b,d,e,f,g,j,k,l});
                contrast = std::max(contrast, range.second - range.first);
                int gx = d+2*g+l - a-2*e-j, gy = j+2*k+l - a-2*b-d;
                int squared = gx*gx + gy*gy;
                if (squared > best) {
                    best = squared;
                    out.gx[i] = gx;
                    out.gy[i] = gy;
                }
            }
            out.contrast[i] = contrast;
            out.strength[i] = std::min(255, int(std::sqrt(best) / 4 + 0.5));
        }
    }
}

// Quantize the normal to four axes. Break plateaus consistently toward
// the earlier pixel, then connect weak ridges to strong ones by hysteresis.
void ridges(int w, int h, Analysis &out, int threshold) {
    const auto &s = out.strength;
    Bytes &edges = out.edges;
    edges.resize(w*h);
    std::vector<int> stack;
    for (int i = 0; i < w*h; ++i) {
        if (2*s[i] < threshold) continue;
        int ax = std::abs(out.gx[i]), ay = std::abs(out.gy[i]);
        int dx = ax*1000 < ay*414 ? 0 : (out.gx[i]*out.gy[i] < 0 ? -1 : 1);
        int dy = ay*1000 < ax*414 ? 0 : 1;
        int x = i%w, y = i/w;
        auto at = [&](int x, int y) {
            return x < 0 || x >= w || y < 0 || y >= h ? 0 : int(s[y*w+x]);
        };
        if (s[i] <= at(x-dx,y-dy) || s[i] < at(x+dx,y+dy)) continue;
        edges[i] = s[i] >= threshold ? 255 : 1;
        if (edges[i] == 255) stack.push_back(i);
    }
    while (!stack.empty()) {
        int i = stack.back(), x = i%w, y = i/w;
        stack.pop_back();
        for (int v = std::max(0,y-1); v <= std::min(h-1,y+1); ++v)
            for (int u = std::max(0,x-1); u <= std::min(w-1,x+1); ++u)
                if (edges[v*w+u] == 1) {
                    edges[v*w+u] = 255;
                    stack.push_back(v*w+u);
                }
    }
    for (auto &value : edges) if (value == 1) value = 0;
}

// Shi-Tomasi response from the 3x3 structure tensor, scaled back into
// brightness units. Retain spatial maxima, strongest first, in raster tie order.
void corners(int w, int h, Analysis &out, const Options &options) {
    if (!options.maxPoints) return;
    Bytes score(w*h);
    for (int y = 1; y+1 < h; ++y) for (int x = 1; x+1 < w; ++x) {
        int xx = 0, xy = 0, yy = 0;
        for (int v = y-1; v <= y+1; ++v) for (int u = x-1; u <= x+1; ++u) {
            int a = out.gx[v*w+u], b = out.gy[v*w+u];
            xx += a*a;
            xy += a*b;
            yy += b*b;
        }
        if (!xx || !yy) continue;
        double eigen = (xx + yy - std::hypot(xx-yy, 2*xy)) / 2;
        if (eigen > 0) score[y*w+x] = std::min(255, int(std::sqrt(eigen)/8 + 0.5));
    }
    std::array<std::vector<int>,256> peaks;
    for (int y = 1; y+1 < h; ++y) for (int x = 1; x+1 < w; ++x) {
        int i = y*w+x;
        if (score[i] < options.cornerThreshold) continue;
        bool maximum = true;
        for (int v = y-1; v <= y+1; ++v) for (int u = x-1; u <= x+1; ++u) {
            int j = v*w+u;
            if (score[j] > score[i] || (score[j] == score[i] && j < i)) maximum = false;
        }
        if (maximum) peaks[score[i]].push_back(i);
    }
    int d = options.minDistance;
    for (int s = 255; s >= options.cornerThreshold; --s) for (int i : peaks[s]) {
        if (!score[i]) continue;
        int x = i%w, y = i/w;
        out.points.push_back({x,y,s});
        if (int(out.points.size()) == options.maxPoints) return;
        for (int v = std::max(0,y-d); v <= std::min(h-1,y+d); ++v)
            for (int u = std::max(0,x-d); u <= std::min(w-1,x+d); ++u)
                if ((v-y)*(v-y)+(u-x)*(u-x) < d*d) score[v*w+u] = 0;
    }
}

bool selected(const Image &image, const Analysis &out, const Options &options, int i) {
    auto p = image.pixels.data() + 4*i;
    if (options.mode == Selection::edges) return out.edges[i] != 0;
    if (options.mode == Selection::alpha) return p[3] >= out.threshold;
    if (!p[3]) return false;
    if (options.mode == Selection::color) {
        for (int c = 0; c < 3; ++c)
            if (std::abs(p[c] - ((options.color >> (16-8*c)) & 255)) > options.tolerance) return false;
        return true;
    }
    if (out.threshold < 0) return false;
    return options.mode == Selection::light ? out.luma[i] >= out.threshold : out.luma[i] < out.threshold;
}

// Walk exposed sides clockwise with the selected pixel on the right. At
// a diagonal contact turn right, preserving four-connected foreground.
// Whole rings are emitted or the region falls back to its exact label mask.
void contours(int w, int h, Analysis &out) {
    Bytes visited(w*h);
    int vertices = 65536, rings = 4096;
    auto label = [&](int x, int y) {
        return x < 0 || x >= w || y < 0 || y >= h ? 0 : int(out.labels[y*w+x]);
    };
    constexpr int dx[] = {1,0,-1,0}, dy[] = {0,1,0,-1};
    for (int i = 0; i < w*h; ++i) {
        int id = out.labels[i];
        if (!id) continue;
        auto &region = out.regions[id-1];
        for (int side = 0; side < 4 && region.complete; ++side) {
            int x = i%w, y = i/w, d = side;
            if ((visited[i] & (1<<d)) || label(x+dy[d],y-dx[d]) == id) continue;
            std::vector<int> ring;
            if (rings-- <= 0) region.complete = false;
            while (region.complete) {
                visited[y*w+x] |= 1<<d;
                int u = x+dx[d], v = y+dy[d];
                int next = d;
                if (label(u,v) != id) {
                    next = (d+1)%4;
                } else {
                    x = u;
                    y = v;
                    if (label(u+dy[d],v-dx[d]) == id) {
                        x += dy[d];
                        y -= dx[d];
                        next = (d+3)%4;
                    }
                }
                if (next != d) {
                    if (vertices-- <= 0) { region.complete = false; break; }
                    ring.push_back(x + (next == 1 || next == 2));
                    ring.push_back(y + (next == 2 || next == 3));
                }
                d = next;
                if (y*w+x == i && d == side) break;
            }
            if (region.complete) region.contours.push_back(std::move(ring));
            else region.contours.clear();
        }
    }
}

void components(const Image &image, Analysis &out, const Options &options) {
    int w = image.width, h = image.height, n = w*h;
    out.labels.resize(n);
    if (!options.maxRegions) return;
    Bytes mask(n);
    for (int i = 0; i < n; ++i) mask[i] = selected(image, out, options, i);

    // Keep only the largest components. Two flood passes bound auxiliary
    // storage even for a checkerboard of millions of isolated pixels.
    std::vector<int> pending;
    auto flood = [&](int seed, int from, int to, int id) {
        auto visit = [&](int i) {
            if (mask[i] != from) return;
            mask[i] = to;
            pending.push_back(i);
        };
        visit(seed);
        int x0 = w, y0 = h, x1 = 0, y1 = 0, area = 0;
        double sx = 0, sy = 0;
        while (!pending.empty()) {
            int i = pending.back(), x = i%w, y = i/w;
            pending.pop_back();
            ++area;
            if (id) {
                out.labels[i] = id;
                sx += x;
                sy += y;
                x0 = std::min(x0,x); x1 = std::max(x1,x);
                y0 = std::min(y0,y); y1 = std::max(y1,y);
            }
            if (x) visit(i-1);
            if (x+1 < w) visit(i+1);
            if (y) visit(i-w);
            if (y+1 < h) visit(i+w);
        }
        if (id) out.regions.push_back({x0,y0,x1-x0+1,y1-y0+1,area,sx/area,sy/area,true,{}});
        return area;
    };
    using Candidate = std::pair<int,int>; // area, negative seed (earlier wins)
    std::priority_queue<Candidate,std::vector<Candidate>,std::greater<Candidate>> keep;
    for (int i = 0; i < n; ++i) if (mask[i] == 1) {
        int area = flood(i,1,2,0);
        if (area < options.minArea) continue;
        keep.emplace(area,-i);
        if (int(keep.size()) > options.maxRegions) keep.pop();
    }
    std::vector<int> seeds;
    while (!keep.empty()) {
        seeds.push_back(-keep.top().second);
        keep.pop();
    }
    for (auto it = seeds.rbegin(); it != seeds.rend(); ++it)
        flood(*it,2,0,int(out.regions.size())+1);
    contours(w,h,out);
}

} // namespace

Analysis analyze(const Image &image, const Options &options) {
    check_size(image.width, image.height);
    if (image.pixels.size() != std::size_t(image.width*image.height)*4)
        throw std::invalid_argument("expected tightly packed RGBA pixels");
    auto range = [](int v, int lo, int hi, const char *name) {
        if (v < lo || v > hi)
            throw std::invalid_argument(std::string(name) + " must be in [" +
                                        std::to_string(lo) + ", " + std::to_string(hi) + "]");
    };
    range(int(options.mode),0,int(Selection::edges),"mode");
    range(options.threshold,-1,255,"threshold");
    range(options.color,0,0xffffff,"color");
    range(options.tolerance,0,255,"tolerance");
    range(options.edgeThreshold,1,255,"edgeThreshold");
    range(options.cornerThreshold,1,255,"cornerThreshold");
    range(options.minDistance,1,16384,"minDistance");
    range(options.maxPoints,0,4096,"maxPoints");
    range(options.minArea,1,4096*2160,"minArea");
    range(options.maxRegions,0,1024,"maxRegions");
    if (options.threshold >= 0 && (options.mode == Selection::color || options.mode == Selection::edges))
        throw std::invalid_argument("threshold applies to light, dark and alpha selections");
    Analysis result;
    gradients(image,result);
    ridges(image.width,image.height,result,options.edgeThreshold);
    corners(image.width,image.height,result,options);
    result.threshold = options.threshold;
    if (options.mode == Selection::alpha && result.threshold < 0) result.threshold = 1;
    if ((options.mode == Selection::light || options.mode == Selection::dark) && result.threshold < 0)
        result.threshold = split(image,result.luma);
    components(image,result,options);
    return result;
}

} // namespace freej_image
