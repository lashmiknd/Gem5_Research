// Implementation for RoutingGWO helper (lightweight prototype)


#include "mem/ruby/network/garnet/RoutingGWO.hh"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <iomanip>
#include <numeric>
#include <limits>

namespace gem5 {
namespace ruby {
namespace garnet {

static inline double clamp01(double x) {
    if (std::isnan(x)) return 0.5;
    if (x < 0.0) return 0.0;
    if (x > 1.0) return 1.0;
    return x;
}

std::vector<CandidateScore>
computeCandidateScores(const std::vector<CandidateInfo> &candidates,
                       const std::map<int, GwoRegionStats> &region_stats,
                       const GwoParams &params)
{
    std::vector<CandidateScore> scores;
    scores.reserve(candidates.size());

    const double eps = 1e-9;

    // First compute raw metrics
    double min_alpha = std::numeric_limits<double>::max();
    double max_alpha = 0.0;
    double min_beta = std::numeric_limits<double>::max();
    double max_beta = 0.0;
    double min_delta = std::numeric_limits<double>::max();
    double max_delta = 0.0;

    for (auto &c : candidates) {
        CandidateScore cs;
        cs.link = c.link;
        cs.next_router = c.next_router;
        cs.region_id = c.region_id;

        double cong = 0.0;
        double lat = 0.0;
        double bw = 0.0;
        double age = 0.0;
        double combined = 0.0;

        if (c.region_id != -1 && region_stats.count(c.region_id)) {
            const GwoRegionStats &rs = region_stats.at(c.region_id);
            cong = rs.congestion;
            lat = rs.latency;
            bw = rs.bandwidth;
            age = rs.aging;
            combined = rs.combined;
        } else {
            // unknown region:
            //set neutral small values so candidate is not unfairly favored
            cong = 0.0;
            lat = 0.0;
            bw = 0.0;
            age = 0.0;
            combined = 0.0;
        }

        // raw metrics
        cs.alpha_raw = cong + lat; // lower better
        // effective bandwidth: prefer explicit bandwidth,
        //else combined, else tiny proxy
        double eff_bw = bw;
        if (eff_bw <= eps && combined > eps) eff_bw = combined;
        if (eff_bw <= eps) eff_bw = lat * 1e-3; // tiny fallback
        cs.beta_raw = eff_bw / (age + eps); // higher better
        cs.delta_raw = cong + age; // lower better

        // track min/max
        if (cs.alpha_raw < min_alpha) min_alpha = cs.alpha_raw;
        if (cs.alpha_raw > max_alpha) max_alpha = cs.alpha_raw;
        if (cs.beta_raw < min_beta) min_beta = cs.beta_raw;
        if (cs.beta_raw > max_beta) max_beta = cs.beta_raw;
        if (cs.delta_raw < min_delta) min_delta = cs.delta_raw;
        if (cs.delta_raw > max_delta) max_delta = cs.delta_raw;

        scores.push_back(cs);
    }

    // Normalize into [0,1] with higher == better semantics
    for (auto &cs : scores) {
        // alpha: lower-is-better -> invert
        if (min_alpha == std::numeric_limits<double>::max()) {
            cs.alpha_norm = 0.5;
        } else if (max_alpha == min_alpha) {
            cs.alpha_norm = 0.5;
        } else {
            double t = (cs.alpha_raw - min_alpha) / (max_alpha - min_alpha);
            cs.alpha_norm = clamp01(1.0 - t);
        }

        // beta: higher-is-better
        if (min_beta == std::numeric_limits<double>::max()) {
            cs.beta_norm = 0.5;
        } else if (max_beta == min_beta) {
            cs.beta_norm = 0.5;
        } else {
            double t = (cs.beta_raw - min_beta) / (max_beta - min_beta);
            cs.beta_norm = clamp01(t);
        }

        // delta: lower-is-better -> invert
        if (min_delta == std::numeric_limits<double>::max()) {
            cs.delta_norm = 0.5;
        } else if (max_delta == min_delta) {
            cs.delta_norm = 0.5;
        } else {
            double t = (cs.delta_raw - min_delta) / (max_delta - min_delta);
            cs.delta_norm = clamp01(1.0 - t);
        }
    }

    return scores;
}

int pickBestLinkFromScores(const std::vector<CandidateScore> &scores,
                           const GwoParams &params,
                           const std::map<int, GwoRegionStats> &region_stats)
{
    if (scores.empty()) return -1;

    // normalize weights
    double wa = params.w_alpha;
    double wb = params.w_beta;
    double wd = params.w_delta;
    double sum = wa + wb + wd;
    if (sum <= 0.0) {
        wa = 1.0/3.0; wb = 1.0/3.0; wd = 1.0/3.0;
    } else {
        wa /= sum; wb /= sum; wd /= sum;
    }

    int best_link = -1;
    double best_score = -std::numeric_limits<double>::infinity();

    bool do_log = params.enabled;
    if (do_log) {
        //std::cout << "[RoutingGWO] Candidate scores (link,next_router,region,alpha,beta,delta,combined):\n";
    }

    for (const auto &cs : scores) {
        // Determine per-candidate delta multiplier based on regional predicted
        // congestion/aging. If region stats indicate a hotspot, boost the
        // delta contribution to prioritize avoidance.
        double delta_multiplier = 1.0;
        if (cs.region_id != -1 && region_stats.count(cs.region_id)) {
            const GwoRegionStats &rs = region_stats.at(cs.region_id);
#ifdef PROACTIVE_GWO_EMA
            // When EMA aggregation is enabled, `rs.combined` is expected to be
            // a normalized [0,1] utility combining congestion and aging.
            // Use it to smoothly scale the delta contribution. We map
            // combined==0 -> multiplier 1.0 (no boost), combined==1 ->
            // multiplier MAX_BOOST (max boost). This avoids hard thresholds
            // and makes delta influence proportional to the predicted
            // regional severity.
            if (params.w_delta > 0.0) {
                const double MAX_BOOST = 2.0; // multiplier will be in [1.0, MAX_BOOST]
                double comb = clamp01(rs.combined);
                delta_multiplier = 1.0 + comb * (MAX_BOOST - 1.0);
            } else {
                delta_multiplier = 1.0;
            }
#else
            // Tunable thresholds (congestion expected in arbitrary units;
            // aging normalized 0..1). These are conservative defaults.
            const double CONG_BOOST_THRESHOLD = 75.0;
            const double AGE_BOOST_THRESHOLD = 0.7;
            if (rs.congestion > CONG_BOOST_THRESHOLD || rs.aging > AGE_BOOST_THRESHOLD) {
                delta_multiplier = params.w_delta > 0 ? 1.5 : 1.0; // boost by 1.5 when delta weight exists
            }
#endif
        }

        double combined = wa * cs.alpha_norm + wb * cs.beta_norm + wd * cs.delta_norm * delta_multiplier;
        if (do_log) {
            std::cout << std::fixed << std::setprecision(4)
                      << "[RoutingGWO] link=" << cs.link
                      << " nxt=" << cs.next_router
                      << " reg=" << cs.region_id
                      << " alpha=" << cs.alpha_norm
                      << " beta=" << cs.beta_norm
                      << " delta=" << cs.delta_norm
                      << " delta_mul=" << delta_multiplier
                      << " combined=" << combined << "\n";
        }
        if (combined > best_score) {
            best_score = combined;
            best_link = cs.link;
        }
    }

    // best_link is index number of the chosen output link
    return best_link;
}

void updateWeightsGWO(GwoParams &params,
                      const std::vector<CandidateScore> &recent_scores,
                      const std::map<int, GwoRegionStats> &region_stats)
{
    if (!params.enabled) return;

    // Quick environmental feedback aggregates (simple and cheap)
    // Fa: higher if average latency across observed regions is high
    // Fb: higher if average bandwidth across observed regions is high
    // Fd: higher if average (congestion+aging) is high

    double eps = 1e-9;
    double sum_lat = 0.0, sum_bw = 0.0, sum_cd = 0.0;
    int count = 0;
    for (const auto &kv : region_stats) {
        const GwoRegionStats &rs = kv.second;
        sum_lat += rs.latency;
        sum_bw += rs.bandwidth;
        sum_cd += (rs.congestion + rs.aging);
        ++count;
    }
    if (count == 0) return; // nothing to learn from

    double avg_lat = sum_lat / count;
    double avg_bw  = sum_bw  / count;
    double avg_cd  = sum_cd  / count;

    // Normalize these three into [0,1] by simple min-max using recent_scores ranges
    double min_lat = std::numeric_limits<double>::infinity(), max_lat = 0.0;
    double min_bw = std::numeric_limits<double>::infinity(), max_bw = 0.0;
    double min_cd = std::numeric_limits<double>::infinity(), max_cd = 0.0;

    for (const auto &kv : region_stats) {
        const GwoRegionStats &rs = kv.second;
        if (rs.latency < min_lat) min_lat = rs.latency;
        if (rs.latency > max_lat) max_lat = rs.latency;
        if (rs.bandwidth < min_bw) min_bw = rs.bandwidth;
        if (rs.bandwidth > max_bw) max_bw = rs.bandwidth;
        double cd = rs.congestion + rs.aging;
        if (cd < min_cd) min_cd = cd;
        if (cd > max_cd) max_cd = cd;
    }

    auto norm_val = [&](double v, double vmin, double vmax) -> double {
        if (vmax <= vmin + eps) return 0.5;
        double t = (v - vmin) / (vmax - vmin);
        return clamp01(t);
    };

    double Fa = norm_val(avg_lat, min_lat, max_lat); // higher -> more latency problems
    double Fb = norm_val(avg_bw, min_bw, max_bw);   // higher -> more bandwidth utility
    double Fd = norm_val(avg_cd, min_cd, max_cd);   // higher -> more congestion/aging issues

    // Convert feedback into target weights (we want to increase weight for the metric
    // whose feedback is higher). Map Fa -> alpha, Fb -> beta, Fd -> delta.
    double t_alpha = Fa;
    double t_beta = Fb;
    double t_delta = Fd;

    double tsum = t_alpha + t_beta + t_delta;
    if (tsum <= eps) {
        // no meaningful signal; do nothing
        return;
    }
    t_alpha /= tsum; t_beta /= tsum; t_delta /= tsum;

    // Update weights towards target using learning rate
    params.w_alpha = (1.0 - params.lr) * params.w_alpha + params.lr * t_alpha;
    params.w_beta  = (1.0 - params.lr) * params.w_beta  + params.lr * t_beta;
    params.w_delta = (1.0 - params.lr) * params.w_delta + params.lr * t_delta;

    // Clamp and renormalize
    params.w_alpha = std::max(params.min_weight, params.w_alpha);
    params.w_beta  = std::max(params.min_weight, params.w_beta);
    params.w_delta = std::max(params.min_weight, params.w_delta);

    double s = params.w_alpha + params.w_beta + params.w_delta;
    if (s > eps) {
        params.w_alpha /= s; params.w_beta /= s; params.w_delta /= s;
    }

    // Log the update
    // std::cout << "[RoutingGWO] Updated weights: alpha=" << params.w_alpha
    //           << " beta=" << params.w_beta << " delta=" << params.w_delta << std::endl;
}

} // namespace garnet
} // namespace ruby
} // namespace gem5
