// QCCheck: shows plate and render problems in the viewer (the pixel tests of `welder qc`, io/QC.h).
//   highlight      on: problem pixels are painted; off: the input passes through untouched
//   nan            NaN and infinite values -> magenta
//   negative       negative RGB -> blue
//   over           any RGB above this -> red (0: off)
//   outliers       hot pixels / fireflies and dead pixels (against all 8 neighbours) -> green
//   outlier_ratio, outlier_floor   as `welder qc --outlier`: brighter (darker) than every neighbour by
//                  this factor, and by at least `outlier_floor`
#include <cmath>

#include "core/Engine.h"
#include "io/QC.h"

namespace strata {

namespace {

class QCCheckNode : public Node {
public:
    int identityInput(double) override { return params.flag("highlight", true) ? -1 : 0; }
    Box roi(Engine&, int, const Box& req, double) override { return req.pad(1, 1); }

    void render(RenderArgs& a, Image& out) override {
        const double f = a.frame;
        const bool nan = params.flag("nan", true), neg = params.flag("negative", true), outl = params.flag("outliers", true);
        const float over = (float)params.num("over", f, 0);
        const float ratio = (float)params.num("outlier_ratio", f, 4), floor = (float)params.num("outlier_floor", f, 0.05);
        ImagePtr in = a.fetch(input(0), a.region.pad(1, 1));
        out.copyFrom(*in);
        const int ri = in->ch("R"), gi = in->ch("G"), bi = in->ch("B");
        const int oR = out.ch("R"), oG = out.ch("G"), oB = out.ch("B"), oA = out.ch("A");
        const int n = out.nch();
        auto luma = [&](int x, int y) {
            if (!in->bounds.contains(x, y)) return 0.0f;
            const float l = qc::lumaOf(in->px(x, y), ri, gi, bi);
            return std::isfinite(l) ? l : 0.0f;
        };
        for (int y = out.bounds.y1; y < out.bounds.y2; ++y) {
            float* o = out.row(y);
            for (int x = out.bounds.x1; x < out.bounds.x2; ++x, o += n) {
                const float* p = in->px(x, y);
                float col[3];
                bool hit = false;
                bool bad = false;
                for (int c = 0; c < in->nch(); ++c)
                    if (!std::isfinite(p[c])) bad = true;
                if (nan && bad) { col[0] = 1, col[1] = 0, col[2] = 1; hit = true; }
                if (!hit && neg) {
                    for (int c : {ri, gi, bi})
                        if (c >= 0 && p[c] < -1e-4f) { col[0] = 0, col[1] = 0.2f, col[2] = 1; hit = true; break; }
                }
                if (!hit && over > 0) {
                    for (int c : {ri, gi, bi})
                        if (c >= 0 && p[c] > over) { col[0] = 1, col[1] = 0, col[2] = 0; hit = true; break; }
                }
                if (!hit && outl) {
                    const float l = luma(x, y);
                    float nmax = -1e30f, nmin = 1e30f;
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dx = -1; dx <= 1; ++dx)
                            if (dx || dy) {
                                const float v = luma(x + dx, y + dy);
                                nmax = std::max(nmax, v);
                                nmin = std::min(nmin, v);
                            }
                    if ((l > ratio * std::max(nmax, 0.0f) && l - nmax > floor) || (nmin > floor && l * ratio < nmin)) {
                        col[0] = 0, col[1] = 1, col[2] = 0;
                        hit = true;
                    }
                }
                if (!hit) continue;
                if (oR >= 0) o[oR] = col[0];
                if (oG >= 0) o[oG] = col[1];
                if (oB >= 0) o[oB] = col[2];
                if (oA >= 0) o[oA] = 1;
            }
        }
    }
};

}  // namespace

void registerQCNodes() {
    NodeRegistry::instance().add("QCCheck", [] { return std::make_unique<QCCheckNode>(); });
}

}  // namespace strata
