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

namespace strata::qc {

struct RepairOptions {
    std::string platePattern;      // the sequence checked ("plate.####.exr"), absolute
    std::string dir;               // where the comp, the masks and the repaired frames go
    std::string interpolator = "OFlow";  // or "RIFE" (needs its models)
    std::set<std::string> skip;    // checks not to repair ("hot_pixel", "flicker", ...)
    bool fixNegatives = false;
};

// Fills each issue's `fix` / `fixable`, writes the mask sequence, and returns the comp (.weld JSON).
// Sets report.repairComp (not written yet) and report.repairedPattern.
json planRepair(Report& report, const RepairOptions& o);

// After --render: marks each issue "fixed" or "remaining" against the report of the repaired frames.
void markAfter(Report& report, const Report& after);

}  // namespace strata::qc
