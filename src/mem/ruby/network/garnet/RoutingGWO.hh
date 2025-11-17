// Lightweight GWO-style routing helper (prototype)
// Provides candidate metric computation, scoring and a tiny adaptive updater.

#ifndef GARNET_ROUTING_GWO_HH
#define GARNET_ROUTING_GWO_HH

#include <vector>
#include <map>

namespace gem5 {
namespace ruby {
namespace garnet {

// Region-level stats used by the GWO module (independent type)
struct GwoRegionStats {
    double congestion = 0.0;
    double latency = 0.0; // Utility_lat
    double bandwidth = 0.0; // Utility_bw
    double aging = 0.0; // Aging
    double combined = 0.0; // Utility_combined
};

// Candidate (link) description prepared by caller
struct CandidateInfo {
    int link = -1;        // link index
    int next_router = -1; // resolved next-hop router id (or -1)
    int region_id = -1;   // region id (or -1)
};

// Per-candidate computed scores and raw metrics
struct CandidateScore {
    int link = -1;
    int next_router = -1;
    int region_id = -1;

    double alpha_raw = 0.0;   // latency+congestion (lower better)
    double beta_raw = 0.0;    // bandwidth/(aging+eps) (higher better)
    double delta_raw = 0.0;   // congestion+aging (lower better)

    double alpha_norm = 0.5;  // normalized to [0,1] (higher better)
    double beta_norm = 0.5;
    double delta_norm = 0.5;

    double combined_score = 0.0; // final weighted score
};

// Simple parameter/state container
struct GwoParams {
    bool enabled = true;
    int update_interval = 1000;
    double lr = 0.05;
    double min_weight = 0.01;

    double w_alpha = 0.6;
    double w_beta = 0.3;
    double w_delta = 0.1;
};

// API
std::vector<CandidateScore>
computeCandidateScores(const std::vector<CandidateInfo> &candidates,
                       const std::map<int, GwoRegionStats> &region_stats,
                       const GwoParams &params);

int pickBestLinkFromScores(const std::vector<CandidateScore> &scores,
                           const GwoParams &params,
                           const std::map<int, GwoRegionStats> &region_stats);

void updateWeightsGWO(GwoParams &params,
                      const std::vector<CandidateScore> &recent_scores,
                      const std::map<int, GwoRegionStats> &region_stats);

} // namespace garnet
} // namespace ruby
} // namespace gem5

#endif // GARNET_ROUTING_GWO_HH
// Lightweight GWO-style routing helper (prototype)
// Provides candidate metric computation, scoring and a tiny adaptive updater.
// This module is intentionally self-contained so it can be enabled/disabled
// from `RoutingUnit` with a single include and call.

#ifndef GARNET_ROUTING_GWO_HH
#define GARNET_ROUTING_GWO_HH

#include <vector>
#include <map>

namespace gem5 {
namespace ruby {
namespace garnet {

// Internal RegionStats structure for the GWO module. We keep this separate
// from the file-local RegionStats used elsewhere and convert explicitly
// in the caller (RoutingUnit) to avoid linkage/order problems.
struct GwoRegionStats {
    double congestion = 0.0;
    double latency = 0.0; // Utility_lat
    double bandwidth = 0.0; // Utility_bw
    double aging = 0.0; // Aging
    double combined = 0.0; // Utility_combined
};

// Input info per candidate link prepared by the caller (RoutingUnit)
struct CandidateInfo {
    int link = -1;        // link index
    int next_router = -1; // resolved next-hop router id (or -1)
    int region_id = -1;   // region id (or -1)
};

// Computed per-candidate normalized scores and raw metrics
struct CandidateScore {
    int link = -1;
    int next_router = -1;
    int region_id = -1;

    double alpha_raw = 0.0;   // latency+congestion (lower is better)
    double beta_raw = 0.0;    // bandwidth/(aging+eps) (higher is better)
    double delta_raw = 0.0;   // congestion+aging (lower is better)

    double alpha_norm = 0.5;  // normalized to [0,1], higher==better
    double beta_norm = 0.5;
    double delta_norm = 0.5;

    double combined_score = 0.0; // weighted sum (higher is better)
};

// Tunable parameters and state for the lightweight GWO prototype
struct GwoParams {
    bool enabled = false;          // top-level toggle
    int update_interval = 1000;    // how often to run updates (caller controls timing)
    double lr = 0.05;              // learning rate for adaptive updates
    double min_weight = 0.01;      // minimum weight clamp

    // initial (or current) raw weights; they will be renormalized internally
    double w_alpha = 0.6;
    double w_beta = 0.3;
    double w_delta = 0.1;
};

// Compute per-candidate raw and normalized metrics. The caller must prepare
// CandidateInfo vector (with region ids resolved) and pass a region_stats map.
std::vector<CandidateScore>
computeCandidateScores(const std::vector<CandidateInfo> &candidates,
                       const std::map<int, GwoRegionStats> &region_stats,
                       const GwoParams &params);

// Pick the best link from computed scores using the weights in params.
// Returns the chosen link index, or -1 if no candidate available.
int pickBestLinkFromScores(const std::vector<CandidateScore> &scores,
                           const GwoParams &params);

// Lightweight adaptive update that nudges params.w_* towards observed
// environmental feedback using a simple learning rule. The function mutates
// params in-place.
void updateWeightsGWO(GwoParams &params,
                      const std::vector<CandidateScore> &recent_scores,
                      const std::map<int, GwoRegionStats> &region_stats);

} // namespace garnet
} // namespace ruby
} // namespace gem5

#endif // GARNET_ROUTING_GWO_HH
