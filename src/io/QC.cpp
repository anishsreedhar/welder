#include "QC.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <mutex>
#include <sstream>

#include "../core/Parallel.h"
#include "ImageIO.h"

namespace strata::qc {

namespace {

constexpr int kThumbW = 32, kThumbH = 18;
constexpr size_t kHitsKept = 1000;  // per frame, per kind: enough to find stuck pixels across a shot

double median(std::vector<double> v) {
    if (v.empty()) return 0;
    const size_t m = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + (long)m, v.end());
    double r = v[m];
    if (v.size() % 2 == 0) r = 0.5 * (r + *std::max_element(v.begin(), v.begin() + (long)m));
    return r;
}

std::string fmtNum(double v, int prec = 3) {
    char b[64];
    std::snprintf(b, sizeof b, "%.*g", prec, v);
    return b;
}

std::string joinSet(const std::set<std::string>& s) {
    std::string r;
    for (auto& x : s) r += (r.empty() ? "" : ", ") + x;
    return r;
}

std::string htmlEscape(const std::string& s) {
    std::string r;
    for (char c : s) {
        if (c == '<') r += "&lt;";
        else if (c == '>') r += "&gt;";
        else if (c == '&') r += "&amp;";
        else if (c == '"') r += "&quot;";
        else r += c;
    }
    return r;
}

}  // namespace

FrameStats analyzeFrame(const Image& img, const Format& fmt, const Options& o) {
    FrameStats s;
    s.ok = true;
    s.width = fmt.width;
    s.height = fmt.height;
    s.bounds = img.bounds;
    s.channels = img.channels;
    const int W = fmt.width, H = fmt.height;
    s.pixels = (long long)W * H;
    const int nch = img.nch();
    const int ri = img.ch("R"), gi = img.ch("G"), bi = img.ch("B");

    // Bad values, over every channel of the data window.
    std::mutex mu;
    std::vector<long long> nanBy(nch, 0), infBy(nch, 0);
    long long neg = 0;
    const Box& db = img.bounds;
    parallelFor(db.height(), 16, [&](long a, long b) {
        std::vector<long long> ln(nch, 0), li(nch, 0);
        long long lneg = 0;
        for (long r = a; r < b; ++r) {
            const float* p = img.row(db.y1 + (int)r);
            for (int x = 0; x < db.width(); ++x, p += nch) {
                for (int c = 0; c < nch; ++c) {
                    const float v = p[c];
                    if (std::isnan(v)) ++ln[c];
                    else if (std::isinf(v)) ++li[c];
                }
                if ((ri >= 0 && p[ri] < -1e-4f) || (gi >= 0 && p[gi] < -1e-4f) || (bi >= 0 && p[bi] < -1e-4f)) ++lneg;
            }
        }
        std::lock_guard<std::mutex> lk(mu);
        for (int c = 0; c < nch; ++c) nanBy[c] += ln[c], infBy[c] += li[c];
        neg += lneg;
    });
    for (int c = 0; c < nch; ++c) {
        s.nan += nanBy[c];
        s.inf += infBy[c];
        if (nanBy[c]) s.nanChannels.insert(img.channels[c]);
        if (infBy[c]) s.infChannels.insert(img.channels[c]);
    }
    s.negative = neg;
    if (W <= 0 || H <= 0) return s;

    // Luma over the format (black outside the data window), and the brightest channel value.
    std::vector<float> L((size_t)W * H, 0.0f);
    std::vector<uint8_t> bad((size_t)W * H, 0);  // NaN / inf: reported as such, left out of the outlier tests
    float maxCh = 0;
    for (int y = 0; y < H; ++y) {
        if (y < db.y1 || y >= db.y2) continue;
        const int x0 = std::max(0, db.x1), x1 = std::min(W, db.x2);
        for (int x = x0; x < x1; ++x) {
            const float* p = img.px(x, y);
            float l = lumaOf(p, ri, gi, bi);
            if (!std::isfinite(l)) l = 0, bad[(size_t)y * W + x] = 1;
            for (int c = 0; c < nch; ++c)
                if (!std::isfinite(p[c])) bad[(size_t)y * W + x] = 1;
            L[(size_t)y * W + x] = l;
            for (int c : {ri, gi, bi})
                if (c >= 0 && std::isfinite(p[c])) maxCh = std::max(maxCh, p[c]);
        }
    }
    double sum = 0;
    float mn = L[0], mx = L[0];
    for (float v : L) sum += v, mn = std::min(mn, v), mx = std::max(mx, v);
    s.meanLuma = sum / (double)L.size();
    s.minLuma = mn;
    s.maxLuma = mx;

    // Clipped: pixels whose brightest channel sits at the frame's maximum (not a flat frame).
    if (maxCh > 1e-6f) {
        const float tol = 1e-6f * std::max(1.0f, maxCh);
        long long at = 0, inside = 0;
        for (int y = std::max(0, db.y1); y < std::min(H, db.y2); ++y)
            for (int x = std::max(0, db.x1); x < std::min(W, db.x2); ++x) {
                const float* p = img.px(x, y);
                float m = 0;
                for (int c : {ri, gi, bi})
                    if (c >= 0 && std::isfinite(p[c])) m = std::max(m, p[c]);
                if (m >= maxCh - tol) ++at;
                ++inside;
            }
        const double pct = inside ? 100.0 * (double)at / (double)inside : 0;
        s.clippedPercent = pct < 95.0 ? pct : 0;  // a flat frame (slate, solid) isn't clipping
    }

    // Display-encoded luma for the texture measures (so they follow what a viewer sees).
    std::vector<float> E(L.size());
    for (size_t i = 0; i < L.size(); ++i) E[i] = linearToSrgb(std::clamp(L[i], 0.0f, 1.0f));
    auto e = [&](int x, int y) { return E[(size_t)y * W + x]; };

    if (W >= 3 && H >= 3) {
        double lap = 0, imm = 0;
        long long hot = 0, dead = 0;
        std::vector<PixelHit> hotList, deadList;
        parallelFor(H - 2, 16, [&](long a, long b) {
            double llap = 0, limm = 0;
            long long lhot = 0, ldead = 0;
            std::vector<PixelHit> lh, ld;
            for (long r = a; r < b; ++r) {
                const int y = (int)r + 1;
                for (int x = 1; x < W - 1; ++x) {
                    const float c = e(x, y);
                    const float n = e(x, y + 1), so = e(x, y - 1), w = e(x - 1, y), ea = e(x + 1, y);
                    const float ne = e(x + 1, y + 1), nw = e(x - 1, y + 1), se = e(x + 1, y - 1), sw = e(x - 1, y - 1);
                    llap += std::fabs(4 * c - n - so - w - ea);
                    limm += std::fabs(4 * c - 2 * (n + so + w + ea) + (ne + nw + se + sw));
                    // outliers, in linear light against all 8 neighbours
                    if (bad[(size_t)y * W + x]) continue;
                    const float l = L[(size_t)y * W + x];
                    float nmax = -1e30f, nmin = 1e30f;
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dx = -1; dx <= 1; ++dx) {
                            if ((!dx && !dy) || bad[(size_t)(y + dy) * W + (x + dx)]) continue;
                            const float v = L[(size_t)(y + dy) * W + (x + dx)];
                            nmax = std::max(nmax, v);
                            nmin = std::min(nmin, v);
                        }
                    if (l > (float)o.outlierRatio * std::max(nmax, 0.0f) && l - nmax > (float)o.outlierFloor) {
                        ++lhot;
                        if (lh.size() < kHitsKept) lh.push_back({x, y, l});
                    } else if (nmin > (float)o.outlierFloor && l * (float)o.outlierRatio < nmin) {
                        ++ldead;
                        if (ld.size() < kHitsKept) ld.push_back({x, y, l});
                    }
                }
            }
            std::lock_guard<std::mutex> lk(mu);
            lap += llap;
            imm += limm;
            hot += lhot;
            dead += ldead;
            for (auto& h : lh)
                if (hotList.size() < kHitsKept) hotList.push_back(h);
            for (auto& h : ld)
                if (deadList.size() < kHitsKept) deadList.push_back(h);
        });
        const double interior = (double)(W - 2) * (H - 2);
        s.sharpness = lap / interior;
        s.noise = imm * std::sqrt(3.14159265358979323846 / 2.0) / (6.0 * interior);
        s.hotPixels = hot;
        s.deadPixels = dead;
        auto byPos = [](const PixelHit& a, const PixelHit& b) { return a.y != b.y ? a.y > b.y : a.x < b.x; };
        std::sort(hotList.begin(), hotList.end(), byPos);
        std::sort(deadList.begin(), deadList.end(), byPos);
        s.hot = std::move(hotList);
        s.dead = std::move(deadList);
    }

    // Compression blocking: codecs leave a small step at almost every 8-pixel block edge. Compare
    // the step across block edges with the step at each of the other seven positions in the block
    // (it must beat all of them, so a regular pattern in the picture isn't taken for blocking). Blocks are laid out
    // from the top-left of the file, so rows count down from the top.
    if (W >= 32 && H >= 32) {
        constexpr int kBins = 1000;
        constexpr double kBin = 1e-4;  // steps of 0 .. 0.1 in display-encoded luma
        std::vector<std::vector<long long>> hist(8, std::vector<long long>(kBins + 1, 0));
        auto add = [&](int phase, float a, float b) {
            hist[phase][std::min(kBins, (int)(std::fabs(a - b) / kBin))]++;
        };
        for (int y = 0; y < H; ++y)
            for (int x = 0; x + 1 < W; ++x) add((x + 1) % 8, e(x + 1, y), e(x, y));
        for (int r = 0; r + 1 < H; ++r) {
            const int y = H - 1 - r;  // file row r, and the one below it
            for (int x = 0; x < W; ++x) add((r + 1) % 8, e(x, y), e(x, y - 1));
        }
        // The typical step over all positions sets a cap: steps above it (picture edges) count only
        // up to it, so a few hard edges on the grid can't decide the result. Mean of capped steps,
        // not the median: in 8-bit footage most steps are exactly 0, blocked or not.
        std::vector<long long> all(kBins + 1, 0);
        for (auto& h : hist)
            for (int i = 0; i <= kBins; ++i) all[i] += h[i];
        long long total = 0, acc = 0;
        for (long long v : all) total += v;
        double globalMed = 0;
        for (int i = 0; i <= kBins; ++i)
            if ((acc += all[i]) * 2 >= total) { globalMed = (i + 0.5) * kBin; break; }
        const double cap = std::max(0.01, 4 * globalMed);
        auto cappedMean = [&](const std::vector<long long>& h) {
            double s2 = 0;
            long long n = 0;
            for (int i = 0; i <= kBins; ++i) s2 += h[i] * std::min(cap, i == 0 ? 0.0 : (i + 0.5) * kBin), n += h[i];
            return n ? s2 / n : 0.0;
        };
        std::vector<double> others;
        for (int p = 1; p < 8; ++p) others.push_back(cappedMean(hist[p]));
        constexpr double eps = 5e-4;  // steps this small are invisible
        s.blockiness = (cappedMean(hist[0]) + eps) / (*std::max_element(others.begin(), others.end()) + eps);
    }

    // Thumbnail (box-averaged luma) to find repeated frames.
    s.thumb.assign(kThumbW * kThumbH, 0.0f);
    for (int ty = 0; ty < kThumbH; ++ty)
        for (int tx = 0; tx < kThumbW; ++tx) {
            const int x0 = tx * W / kThumbW, x1 = std::max(x0 + 1, (tx + 1) * W / kThumbW);
            const int y0 = ty * H / kThumbH, y1 = std::max(y0 + 1, (ty + 1) * H / kThumbH);
            double acc = 0;
            long n = 0;
            for (int y = y0; y < std::min(y1, H); ++y)
                for (int x = x0; x < std::min(x1, W); ++x) acc += L[(size_t)y * W + x], ++n;
            s.thumb[(size_t)ty * kThumbW + tx] = n ? (float)(acc / n) : 0.0f;
        }
    return s;
}

Report buildReport(std::vector<FrameStats> frames, const std::string& source, const Options& o) {
    Report r;
    r.source = source;
    std::sort(frames.begin(), frames.end(), [](const FrameStats& a, const FrameStats& b) { return a.frame < b.frame; });
    auto add = [&](long f, const std::string& check, bool error, const std::string& msg, int x = -1, int y = -1) {
        Issue i;
        i.frame = f;
        i.check = check;
        i.severity = error ? "error" : "warning";
        i.message = msg;
        i.x = x;
        i.y = y;
        r.issues.push_back(i);
    };

    std::vector<const FrameStats*> ok;
    for (auto& f : frames)
        if (f.ok) ok.push_back(&f);
    const FrameStats* ref = ok.empty() ? nullptr : ok.front();

    // Pixels that are outliers in most frames: a stuck or dead sensor pixel (or a bad render tile).
    std::map<std::pair<int, int>, int> hotCount, deadCount;
    for (auto* f : ok) {
        for (auto& h : f->hot) ++hotCount[{h.x, h.y}];
        for (auto& h : f->dead) ++deadCount[{h.x, h.y}];
    }
    std::set<std::pair<int, int>> stuck;
    if (ok.size() >= 3) {
        const double need = std::max(2.0, ok.size() * o.stuckPercent / 100.0);
        for (auto* m : {&hotCount, &deadCount}) {
            const bool isHot = m == &hotCount;
            for (auto& [pos, n] : *m)
                if (n >= need) {
                    stuck.insert(pos);
                    Issue i;
                    i.allFrames = true;
                    i.check = isHot ? "stuck_pixel" : "dead_pixel";
                    i.severity = "error";
                    i.message = std::string(isHot ? "stuck (hot) pixel" : "dead pixel") + " at " + std::to_string(pos.first) +
                                "," + std::to_string(pos.second) + " in " + std::to_string(n) + " of " +
                                std::to_string(ok.size()) + " frames";
                    i.x = pos.first;
                    i.y = pos.second;
                    r.issues.push_back(i);
                }
        }
    }

    for (auto& f : frames) {
        if (!f.ok) {
            add(f.frame, "missing", true, f.error.empty() ? "frame could not be read" : f.error);
            continue;
        }
        if (ref && (f.width != ref->width || f.height != ref->height))
            add(f.frame, "format", true,
                "format " + std::to_string(f.width) + "x" + std::to_string(f.height) + " (frame " +
                    std::to_string(ref->frame) + " is " + std::to_string(ref->width) + "x" + std::to_string(ref->height) + ")");
        if (ref && f.channels != ref->channels) add(f.frame, "channels", false, "channels differ from frame " + std::to_string(ref->frame));
        if (f.nan) add(f.frame, "nan", true, std::to_string(f.nan) + " NaN values (" + joinSet(f.nanChannels) + ")");
        if (f.inf) add(f.frame, "inf", true, std::to_string(f.inf) + " infinite values (" + joinSet(f.infChannels) + ")");
        if (f.negative)
            add(f.frame, "negative", o.negativesAreErrors,
                std::to_string(f.negative) + " pixels with negative RGB (" + fmtNum(100.0 * f.negative / std::max(1LL, f.pixels)) + "%)");
        if (f.maxLuma < 1e-5) add(f.frame, "black", false, "black frame");
        if (f.clippedPercent > o.clipPercent)
            add(f.frame, "clipped", false, fmtNum(f.clippedPercent) + "% of pixels clipped at the frame's maximum");
        if (f.blockiness > o.blockiness)
            add(f.frame, "blocking", false, "compression blocking (block-edge energy " + fmtNum(f.blockiness) + "x)");
        int listed = 0;
        long long transientHot = 0;
        for (auto& h : f.hot)
            if (!stuck.count({h.x, h.y})) {
                ++transientHot;
                if (listed++ < o.maxPixelsListed)
                    add(f.frame, "hot_pixel", false, "hot pixel / firefly at " + std::to_string(h.x) + "," + std::to_string(h.y) + " (" + fmtNum(h.value) + ")", h.x, h.y);
            }
        if (transientHot > o.maxPixelsListed)
            add(f.frame, "hot_pixel", false, std::to_string(f.hotPixels) + " hot pixels in this frame (first " + std::to_string(o.maxPixelsListed) + " listed)");
        listed = 0;
        for (auto& h : f.dead)
            if (!stuck.count({h.x, h.y}) && listed++ < o.maxPixelsListed)
                add(f.frame, "dark_pixel", false, "dark pixel at " + std::to_string(h.x) + "," + std::to_string(h.y), h.x, h.y);
    }

    // Across the shot.
    if (ok.size() >= 3) {
        std::vector<double> sharp, noise;
        for (auto* f : ok) sharp.push_back(f->sharpness), noise.push_back(f->noise);
        const double medSharp = median(sharp), medNoise = median(noise);
        for (size_t i = 0; i < ok.size(); ++i) {
            const FrameStats& f = *ok[i];
            // flicker: a brightness spike or dip against the frames around it (not a fade: it comes back)
            if (i > 0 && i + 1 < ok.size() && f.meanLuma > 1e-3) {
                std::vector<double> around;
                for (long k = (long)i - 2; k <= (long)i + 2; ++k)
                    if (k >= 0 && k < (long)ok.size() && k != (long)i) around.push_back(ok[(size_t)k]->meanLuma);
                const double med = median(around);
                const double dev = 100.0 * (f.meanLuma - med) / std::max(med, 1e-4);
                const double dp = f.meanLuma - ok[i - 1]->meanLuma, dn = f.meanLuma - ok[i + 1]->meanLuma;
                if (std::fabs(dev) > o.flickerPercent && dp * dn > 0)
                    add(f.frame, "flicker", false, std::string("flicker: ") + (dev > 0 ? "+" : "") + fmtNum(dev) + "% brightness against neighbouring frames");
            }
            // a frame identical to the previous one (plates have grain: a repeat is a stuck frame)
            if (i > 0 && !f.thumb.empty() && f.thumb.size() == ok[i - 1]->thumb.size() && f.maxLuma > 1e-5) {
                double d = 0;
                for (size_t k = 0; k < f.thumb.size(); ++k) d += std::fabs(f.thumb[k] - ok[i - 1]->thumb[k]);
                if (d / f.thumb.size() < 1e-7) add(f.frame, "duplicate", false, "identical to frame " + std::to_string(ok[i - 1]->frame) + " (repeated frame)");
            }
            if (medSharp > 1e-4 && f.sharpness < medSharp * (1.0 - o.softPercent / 100.0))
                add(f.frame, "soft", false, "soft frame: sharpness " + fmtNum(100.0 * (1.0 - f.sharpness / medSharp)) + "% below the shot");
            if (medNoise > 1e-5 && std::fabs(f.noise - medNoise) / medNoise * 100.0 > o.noisePercent)
                add(f.frame, "noise", false, std::string("grain / noise level ") + (f.noise > medNoise ? "+" : "") +
                                                 fmtNum(100.0 * (f.noise - medNoise) / medNoise) + "% against the shot");
        }
    }

    std::stable_sort(r.issues.begin(), r.issues.end(), [](const Issue& a, const Issue& b) {
        if (a.allFrames != b.allFrames) return a.allFrames;
        return a.frame < b.frame;
    });
    for (auto& i : r.issues) (i.severity == "error" ? r.errors : r.warnings)++;
    r.frames = std::move(frames);
    return r;
}

json Report::toJson() const {
    json j;
    j["source"] = source;
    j["pass"] = pass();
    j["errors"] = errors;
    j["warnings"] = warnings;
    j["issues"] = json::array();
    for (auto& i : issues) {
        json ij = {{"check", i.check}, {"severity", i.severity}, {"message", i.message}};
        if (i.allFrames) ij["frame"] = "all";
        else ij["frame"] = i.frame;
        if (i.x >= 0) ij["x"] = i.x, ij["y"] = i.y;
        if (!i.fix.empty()) ij["fix"] = i.fix, ij["fixable"] = i.fixable;
        if (!i.after.empty()) ij["after_repair"] = i.after;
        j["issues"].push_back(ij);
    }
    if (!repairComp.empty()) j["repair_comp"] = repairComp, j["repaired"] = repairedPattern;
    if (after) j["after_repair"] = after->toJson();
    j["frames"] = json::array();
    for (auto& f : frames) {
        json fj = {{"frame", f.frame}, {"source", f.source}, {"ok", f.ok}};
        if (!f.ok) {
            fj["error"] = f.error;
        } else {
            fj["width"] = f.width;
            fj["height"] = f.height;
            fj["channels"] = f.channels;
            fj["nan"] = f.nan;
            fj["inf"] = f.inf;
            fj["negative"] = f.negative;
            fj["mean_luma"] = f.meanLuma;
            fj["min_luma"] = f.minLuma;
            fj["max_luma"] = f.maxLuma;
            fj["clipped_percent"] = f.clippedPercent;
            fj["sharpness"] = f.sharpness;
            fj["noise"] = f.noise;
            fj["blockiness"] = f.blockiness;
            fj["hot_pixels"] = f.hotPixels;
            fj["dead_pixels"] = f.deadPixels;
        }
        j["frames"].push_back(fj);
    }
    return j;
}

namespace {

// A small line chart of one measure over the frames, frames with issues of `checks` marked.
std::string svgChart(const Report& r, const std::string& title, double FrameStats::*field, const std::set<std::string>& checks) {
    std::vector<std::pair<long, double>> pts;
    for (auto& f : r.frames)
        if (f.ok) pts.emplace_back(f.frame, f.*field);
    if (pts.size() < 2) return "";
    std::set<long> marked;
    for (auto& i : r.issues)
        if (!i.allFrames && checks.count(i.check)) marked.insert(i.frame);
    double lo = pts[0].second, hi = lo;
    for (auto& p : pts) lo = std::min(lo, p.second), hi = std::max(hi, p.second);
    if (hi - lo < 1e-9) hi = lo + 1e-3, lo -= 1e-3;
    const double W = 640, H = 150, L = 56, R = 12, T = 12, B = 26;
    const long f0 = pts.front().first, f1 = pts.back().first;
    auto X = [&](long f) { return L + (W - L - R) * (f1 > f0 ? double(f - f0) / double(f1 - f0) : 0.5); };
    auto Y = [&](double v) { return T + (H - T - B) * (1.0 - (v - lo) / (hi - lo)); };
    std::ostringstream s;
    s << "<figure><figcaption>" << htmlEscape(title) << "</figcaption><svg viewBox='0 0 " << W << " " << H
      << "' role='img' aria-label='" << htmlEscape(title) << " by frame'>";
    s << "<line x1='" << L << "' y1='" << H - B << "' x2='" << W - R << "' y2='" << H - B << "' class='axis'/>";
    s << "<text x='" << L - 6 << "' y='" << Y(hi) + 4 << "' class='lab' text-anchor='end'>" << fmtNum(hi) << "</text>";
    s << "<text x='" << L - 6 << "' y='" << Y(lo) + 4 << "' class='lab' text-anchor='end'>" << fmtNum(lo) << "</text>";
    s << "<text x='" << L << "' y='" << H - 8 << "' class='lab'>" << f0 << "</text>";
    s << "<text x='" << W - R << "' y='" << H - 8 << "' class='lab' text-anchor='end'>" << f1 << "</text>";
    s << "<polyline class='line' points='";
    for (auto& p : pts) s << X(p.first) << "," << Y(p.second) << " ";
    s << "'/>";
    for (auto& p : pts)
        if (marked.count(p.first))
            s << "<circle cx='" << X(p.first) << "' cy='" << Y(p.second) << "' r='4' class='bad'><title>frame " << p.first
              << ": " << fmtNum(p.second) << "</title></circle>";
    s << "</svg></figure>";
    return s.str();
}

}  // namespace

std::string Report::toHtml() const {
    std::ostringstream h;
    long okCount = 0;
    for (auto& f : frames) okCount += f.ok;
    const FrameStats* first = nullptr;
    for (auto& f : frames)
        if (f.ok) { first = &f; break; }
    h << "<!DOCTYPE html><html lang='en'><head><meta charset='utf-8'><title>Welder QC: " << htmlEscape(source)
      << "</title><style>"
         "body{font:15px/1.5 system-ui,sans-serif;margin:32px auto;max-width:1100px;padding:0 16px;color:#1d1d1d;background:#fff}"
         "h1{font-size:22px;font-weight:600;margin:0 0 4px}.src{color:#666;word-break:break-all;margin:0 0 20px}"
         ".badge{display:inline-block;padding:2px 12px;border-radius:6px;font-weight:600;margin-right:8px}"
         ".pass{background:#e3f4ea;color:#14532d}.fail{background:#fde8e8;color:#7f1d1d}"
         ".stats{display:flex;gap:28px;margin:18px 0 26px;flex-wrap:wrap}.stats div b{display:block;font-size:22px}"
         ".stats div span{color:#666;font-size:13px}"
         "figure{margin:0 0 18px}figcaption{font-weight:600;margin-bottom:4px}svg{width:100%;height:auto}"
         ".axis{stroke:#bbb;stroke-width:1}.line{fill:none;stroke:#2563eb;stroke-width:1.5}.bad{fill:#dc2626}"
         ".lab{font-size:11px;fill:#666}table{border-collapse:collapse;width:100%;font-size:14px}"
         "th,td{text-align:left;padding:6px 8px;border-bottom:1px solid #eee;vertical-align:top}th{color:#666;font-weight:600}"
         ".error{color:#b91c1c;font-weight:600}.fixed{color:#15803d;font-weight:600}.remaining{color:#b91c1c;font-weight:600}.manual{color:#a16207}code{font-size:13px}"
         ".warning{color:#a16207;font-weight:600}"
         "@media(prefers-color-scheme:dark){body{background:#161616;color:#e8e8e8}.src,.stats div span,th,.lab{color:#aaa;fill:#aaa}"
         "td,th{border-color:#2a2a2a}.pass{background:#12351f;color:#bbf7d0}.fail{background:#3f1515;color:#fecaca}}"
         "</style></head><body>";
    h << "<h1>Plate QC report</h1><p class='src'>" << htmlEscape(source) << "</p>";
    h << "<p><span class='badge " << (pass() ? "pass'>PASS" : "fail'>FAIL") << "</span>" << errors << " error(s), " << warnings
      << " warning(s)</p>";
    h << "<div class='stats'><div><b>" << frames.size() << "</b><span>frames checked</span></div><div><b>" << frames.size() - okCount
      << "</b><span>missing / unreadable</span></div>";
    if (first) h << "<div><b>" << first->width << "×" << first->height << "</b><span>format</span></div><div><b>" << first->channels.size()
                 << "</b><span>channels</span></div>";
    h << "</div>";
    h << svgChart(*this, "Mean brightness (linear luma)", &FrameStats::meanLuma, {"flicker", "black", "duplicate"});
    h << svgChart(*this, "Sharpness (high-frequency energy)", &FrameStats::sharpness, {"soft"});
    h << svgChart(*this, "Noise / grain (estimated sigma)", &FrameStats::noise, {"noise"});
    const bool planned = !repairComp.empty();
    if (after) {
        int fixed = 0, remaining = 0;
        for (auto& i : issues) (i.after == "fixed" ? fixed : remaining)++;
        int added = 0;
        for (auto& a : after->issues) {
            bool known = false;
            for (auto& i : issues)
                if (i.check == a.check && i.allFrames == a.allFrames && (a.allFrames || i.frame == a.frame)) known = true;
            added += !known;
        }
        h << "<h2 style='font-size:18px;font-weight:600'>After repair</h2><p><span class='badge "
          << (after->pass() ? "pass'>PASS" : "fail'>FAIL") << "</span>" << fixed << " of " << issues.size() << " issue(s) fixed, "
          << remaining << " remaining, " << added << " new. Repaired frames: <code>" << htmlEscape(repairedPattern) << "</code></p>";
        if (added) {
            h << "<p>New after repair (check these frames):</p><ul>";
            for (auto& a : after->issues) {
                bool known = false;
                for (auto& i : issues)
                    if (i.check == a.check && i.allFrames == a.allFrames && (a.allFrames || i.frame == a.frame)) known = true;
                if (!known) h << "<li>" << (a.allFrames ? std::string("all") : std::to_string(a.frame)) << ": " << htmlEscape(a.message) << "</li>";
            }
            h << "</ul>";
        }
    } else if (planned) {
        h << "<p>Repair comp: <code>" << htmlEscape(repairComp) << "</code> (open it in Welder to check each repair, then render "
             "<code>Write_repaired</code>).</p>";
    }
    h << "<h2 style='font-size:18px;font-weight:600'>Issues</h2>";
    if (issues.empty()) h << "<p>No issues found.</p>";
    else {
        h << "<table><thead><tr><th>Frame</th><th>Severity</th><th>Check</th><th>Detail</th>";
        if (planned) h << "<th>Repair</th>";
        if (after) h << "<th>After</th>";
        h << "</tr></thead><tbody>";
        for (auto& i : issues) {
            h << "<tr><td>" << (i.allFrames ? std::string("all") : std::to_string(i.frame)) << "</td><td class='" << i.severity
              << "'>" << i.severity << "</td><td>" << htmlEscape(i.check) << "</td><td>" << htmlEscape(i.message) << "</td>";
            if (planned) h << "<td" << (i.fixable ? "" : " class='manual'") << ">" << htmlEscape(i.fix) << "</td>";
            if (after) h << "<td class='" << (i.after == "fixed" ? "fixed'>fixed" : "remaining'>remaining") << "</td>";
            h << "</tr>";
        }
        h << "</tbody></table>";
    }
    h << "<p class='src' style='margin-top:24px'>Coordinates are pixels from the bottom-left corner. Generated by welder qc.</p>";
    h << "</body></html>\n";
    return h.str();
}

}  // namespace strata::qc
