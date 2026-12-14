// Repairs for what `welder qc` found (`welder qc --fix`): a repair comp built from Welder's own
// nodes, each limited to the frames and pixels that need it, for a person to check and render.
//
//   Read (missing frames: nearest)
//    -> Reformat           frames at another resolution, to the shot's format
//    -> NaNKiller          NaN / infinite values (and negatives, when asked) from their neighbours
//    -> Inpaint            stuck / dead pixels and one-frame fireflies, through a mask sequence
//                          written beside the comp (each pixel and the ring around it)
//    -> Switch             missing, repeated, soft and lone black frames: rebuilt by optical flow
//         <- OFlow / RIFE     (or RIFE) from the nearest good frames either side, which a
//         <- TimeWarp         TimeWarp lines up as neighbours
//    -> Deflicker          global, its amount keyed to 1 on the flicker frames only
//    -> Write              the repaired sequence (never over the original)
//
// Compression blocking, clipping, grain mismatches, channel changes and black frames that aren't
// alone are left for a person: they're listed with the reason.
#pragma once

#include <set>
#include <string>

#include "QC.h"

namespace strata { class Engine; }

namespace strata::qc {

struct RepairOptions {
    std::string platePattern;      // the sequence checked ("plate.####.exr"), absolute
    std::string sourceNode;        // set (the editor): the repairs start from this node of the comp,
                                   // with no Read or Write of their own; platePattern is unused
    std::string dir;               // where the comp, the masks and the repaired frames go
    std::string interpolator = "OFlow";  // or "RIFE" (needs its models)
    std::set<std::string> skip;    // checks not to repair ("hot_pixel", "flicker", ...)
    bool fixNegatives = false;
};

// Fills each issue's `fix` / `fixable`, writes the mask sequence, and returns the comp (.weld JSON),
// with "output": the name of the last repair node (what to use downstream).
// Sets report.repairComp (not written yet) and report.repairedPattern (not with sourceNode).
json planRepair(Report& report, const RepairOptions& o);

// Rebuilt frames lose grain (interpolating averages two frames' grain): the Grain intensity that
// gives the rebuilt frames the measured noise of the rest of the shot. `regrain` is the repair's
// Grain node (its intensity is changed while measuring and left at the result). Grain adds
// variance, so noise^2 = base^2 + (k * intensity)^2: measured at 0 and at a test amount, solved,
// refined once.
double calibrateRegrain(Engine& e, Node* regrain, const Report& report, const Options& o);

// After --render: marks each issue "fixed" or "remaining" against the report of the repaired frames.
void markAfter(Report& report, const Report& after);

}  // namespace strata::qc
