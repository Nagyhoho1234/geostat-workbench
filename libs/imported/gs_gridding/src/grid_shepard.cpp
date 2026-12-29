// =============================================================================
//  gs_gridding/src/grid_shepard.cpp -- Task T-043: Modified Shepard's
//  (Franke & Nielson 1980 / Renka QSHEP2D 1988, local WLS quadratics).
// =============================================================================

#include "grid_shepard.hpp"

#include <Eigen/Dense>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <queue>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include <cstddef>
#include <memory>
#include <span>

namespace gs::gridding {

namespace {

constexpr double kInf = std::numeric_limits<double>::infinity();

// -----------------------------------------------------------------------------
//  Local quadratic around a datum
// -----------------------------------------------------------------------------
struct LocalQuad {
    double z0{0.0};   // value at the datum (constraint Q_k(x_k, y_k) = z_k)
    double qx{0.0};   // dQ/dx at datum
    double qy{0.0};   // dQ/dy at datum
    double qxx{0.0};  // 1/2 d2Q/dx2
    double qxy{0.0};  // d2Q/dxdy
    double qyy{0.0};  // 1/2 d2Q/dy2

    [[nodiscard]] inline double eval(double dx, double dy) const noexcept {
        return z0 + qx * dx + qy * dy + qxx * dx * dx + qxy * dx * dy + qyy * dy * dy;
    }
};

// -----------------------------------------------------------------------------
//  KD-tree node
// -----------------------------------------------------------------------------
struct KdNode {
    size_t idx{0};
    int left{-1};
    int right{-1};
    double minx{0.0}, maxx{0.0}, miny{0.0}, maxy{0.0};
    double max_rw{0.0};   // maximum weight radius in this subtree
};

inline double box_dist2(const KdNode& n, double qx, double qy) noexcept {
    double dx = 0.0;
    if (qx < n.minx) dx = n.minx - qx;
    else if (qx > n.maxx) dx = qx - n.maxx;
    double dy = 0.0;
    if (qy < n.miny) dy = n.miny - qy;
    else if (qy > n.maxy) dy = qy - n.maxy;
    return dx * dx + dy * dy;
}

struct HeapItem {
    double d2{0.0};
    size_t idx{0};
};

// priority_queue comparison: top() is the WORST candidate (largest distance,
// then largest index) so the heap can evict it first.
struct WorseFirst {
    bool operator()(const HeapItem& a, const HeapItem& b) const noexcept {
        if (a.d2 != b.d2) return a.d2 < b.d2;
        return a.idx < b.idx;
    }
};

inline bool is_better(const HeapItem& a, const HeapItem& b) noexcept {
    if (a.d2 != b.d2) return a.d2 < b.d2;
    return a.idx < b.idx;
}

using KnnHeap = std::priority_queue<HeapItem, std::vector<HeapItem>, WorseFirst>;

} // namespace

// -----------------------------------------------------------------------------
//  Implementation
// -----------------------------------------------------------------------------
struct ModifiedShepard::Impl {
    ShepardConfig cfg;
    ShepardStats stats;
    std::vector<PipelinePoint> pts;
    std::vector<double> rw;
    std::vector<LocalQuad> quads;
    std::vector<KdNode> nodes;
    std::vector<size_t> order;
    int root{-1};

    // -- KD-tree build --------------------------------------------------------
    int build_node(size_t lo, size_t hi) {
        if (lo >= hi) return -1;
        double minx = pts[order[lo]].x, maxx = minx;
        double miny = pts[order[lo]].y, maxy = miny;
        for (size_t i = lo + 1; i < hi; ++i) {
            const auto& p = pts[order[i]];
            minx = std::min(minx, p.x);
            maxx = std::max(maxx, p.x);
            miny = std::min(miny, p.y);
            maxy = std::max(maxy, p.y);
        }
        const bool split_x = (maxx - minx) >= (maxy - miny);
        const size_t mid = lo + (hi - lo) / 2;
        auto cmp = [&](size_t a, size_t b) {
            const auto& pa = pts[a];
            const auto& pb = pts[b];
            const double ca = split_x ? pa.x : pa.y;
            const double cb = split_x ? pb.x : pb.y;
            if (ca != cb) return ca < cb;
            return a < b;
        };
        std::nth_element(order.begin() + static_cast<std::ptrdiff_t>(lo),
                         order.begin() + static_cast<std::ptrdiff_t>(mid),
                         order.begin() + static_cast<std::ptrdiff_t>(hi), cmp);
        const size_t point_idx = order[mid];
        const int node_id = static_cast<int>(nodes.size());
        nodes.push_back(KdNode{});
        const int l = build_node(lo, mid);
        const int r = build_node(mid + 1, hi);
        KdNode& nd = nodes[static_cast<size_t>(node_id)];
        nd.idx = point_idx;
        nd.left = l;
        nd.right = r;
        nd.minx = nd.maxx = pts[point_idx].x;
        nd.miny = nd.maxy = pts[point_idx].y;
        nd.max_rw = rw[point_idx];
        for (int child : {l, r}) {
            if (child < 0) continue;
            const KdNode& c = nodes[static_cast<size_t>(child)];
            nd.minx = std::min(nd.minx, c.minx);
            nd.maxx = std::max(nd.maxx, c.maxx);
            nd.miny = std::min(nd.miny, c.miny);
            nd.maxy = std::max(nd.maxy, c.maxy);
            nd.max_rw = std::max(nd.max_rw, c.max_rw);
        }
        return node_id;
    }

    void refresh_max_rw(int node) {
        if (node < 0) return;
        KdNode& nd = nodes[static_cast<size_t>(node)];
        double m = rw[nd.idx];
        if (nd.left >= 0) m = std::max(m, nodes[static_cast<size_t>(nd.left)].max_rw);
        if (nd.right >= 0) m = std::max(m, nodes[static_cast<size_t>(nd.right)].max_rw);
        nd.max_rw = m;
    }

    // -- KD-tree queries ------------------------------------------------------
    void knn_search(int node, double qx, double qy, size_t k, KnnHeap& heap) const {
        if (node < 0) return;
        const KdNode& nd = nodes[static_cast<size_t>(node)];
        if (heap.size() == k && box_dist2(nd, qx, qy) > heap.top().d2) return;

        const auto& p = pts[nd.idx];
        const double dx = qx - p.x;
        const double dy = qy - p.y;
        const HeapItem cand{dx * dx + dy * dy, nd.idx};
        if (heap.size() < k) {
            heap.push(cand);
        } else if (is_better(cand, heap.top())) {
            heap.pop();
            heap.push(cand);
        }

        const double dl = nd.left >= 0 ? box_dist2(nodes[static_cast<size_t>(nd.left)], qx, qy) : kInf;
        const double dr = nd.right >= 0 ? box_dist2(nodes[static_cast<size_t>(nd.right)], qx, qy) : kInf;
        if (dl <= dr) {
            knn_search(nd.left, qx, qy, k, heap);
            knn_search(nd.right, qx, qy, k, heap);
        } else {
            knn_search(nd.right, qx, qy, k, heap);
            knn_search(nd.left, qx, qy, k, heap);
        }
    }

    // Fills `out` (sorted by distance, then index) with up to k nearest data.
    void knn(double qx, double qy, size_t k, std::vector<HeapItem>& out) const {
        out.clear();
        if (root < 0 || k == 0) return;
        KnnHeap heap;
        knn_search(root, qx, qy, k, heap);
        out.reserve(heap.size());
        while (!heap.empty()) {
            out.push_back(heap.top());
            heap.pop();
        }
        std::sort(out.begin(), out.end(), [](const HeapItem& a, const HeapItem& b) {
            if (a.d2 != b.d2) return a.d2 < b.d2;
            return a.idx < b.idx;
        });
    }

    void collect_contributors(int node, double qx, double qy,
                              std::vector<size_t>& out) const {
        if (node < 0) return;
        const KdNode& nd = nodes[static_cast<size_t>(node)];
        if (nd.max_rw <= 0.0) return;
        const double bd2 = box_dist2(nd, qx, qy);
        if (bd2 >= nd.max_rw * nd.max_rw) return;
        const auto& p = pts[nd.idx];
        const double dx = qx - p.x;
        const double dy = qy - p.y;
        const double d2 = dx * dx + dy * dy;
        const double r = rw[nd.idx];
        if (d2 < r * r) out.push_back(nd.idx);
        collect_contributors(nd.left, qx, qy, out);
        collect_contributors(nd.right, qx, qy, out);
    }

    // -- Evaluation -----------------------------------------------------------
    double eval_quad(size_t k, double x, double y) const noexcept {
        const auto& p = pts[k];
        return quads[k].eval(x - p.x, y - p.y);
    }

    double evaluate(double x, double y) const;
};

// -----------------------------------------------------------------------------
//  Local WLS quadratic fit
// -----------------------------------------------------------------------------
namespace {

LocalQuad fit_local_quadratic(const std::vector<PipelinePoint>& pts,
                              size_t k,
                              const std::vector<HeapItem>& neigh,
                              double rq_radius,
                              double sigma) {
    const PipelinePoint& pk = pts[k];
    LocalQuad q;
    q.z0 = pk.z;
    if (neigh.empty()) return q;

    // Work in coordinates scaled by the neighbourhood radius for conditioning.
    double rmax = 0.0;
    for (const auto& h : neigh) {
        rmax = std::max(rmax, std::sqrt(h.d2));
    }
    const double s = rmax > 0.0 ? rmax : 1.0;
    // Standard Franke-Nielson / Renka QSHEP2D compactly supported fit radius R_q
    // (strictly > rmax so every neighbor in the N_q set receives positive weight).
    const double rq = (rq_radius > rmax) ? rq_radius : (rmax * 1.01 + 1e-12);

    struct Row {
        double u, v, uu, uv, vv, r, sw;
    };
    std::vector<Row> rows;
    rows.reserve(neigh.size());
    for (const auto& h : neigh) {
        if (h.idx == k) continue;
        const PipelinePoint& p = pts[h.idx];
        const double dx = p.x - pk.x;
        const double dy = p.y - pk.y;
        const double d2 = dx * dx + dy * dy;
        if (d2 == 0.0 && sigma == 0.0) continue;   // coincident duplicate: no geometry
        const double d = std::sqrt(d2);
        const double denom = rq * (d + sigma);
        if (!(denom > 0.0)) continue;
        // Standard Franke-Nielson / Renka weight: w = [max(0, R_q - d) / (R_q * (d + sigma))]^2
        // => sqrt(w) = max(0, R_q - d) / (R_q * (d + sigma)).
        const double sw = std::max(0.0, rq - d) / denom;
        if (!(sw > 0.0) || !std::isfinite(sw)) continue;
        const double u = dx / s;
        const double v = dy / s;
        rows.push_back(Row{u, v, u * u, u * v, v * v, p.z - pk.z, sw});
    }
    if (rows.empty()) return q;

    const Eigen::Index m = static_cast<Eigen::Index>(rows.size());
    const Eigen::Index n = 5;
    Eigen::MatrixXd A = Eigen::MatrixXd::Zero(m, n);
    Eigen::VectorXd b = Eigen::VectorXd::Zero(m);
    for (Eigen::Index i = 0; i < m; ++i) {
        const Row& r = rows[static_cast<size_t>(i)];
        A(i, 0) = r.sw * r.u;
        A(i, 1) = r.sw * r.v;
        A(i, 2) = r.sw * r.uu;
        A(i, 3) = r.sw * r.uv;
        A(i, 4) = r.sw * r.vv;
        b(i) = r.sw * r.r;
    }

    Eigen::ColPivHouseholderQR<Eigen::MatrixXd> qr(A);
    if (qr.rank() == n) {
        const Eigen::VectorXd c = qr.solve(b);
        q.qx = c(0) / s;
        q.qy = c(1) / s;
        q.qxx = c(2) / (s * s);
        q.qxy = c(3) / (s * s);
        q.qyy = c(4) / (s * s);
        return q;
    }

    // Rank-deficient neighbourhood: fall back to a weighted linear fit.
    Eigen::MatrixXd Al = A.leftCols(2);
    Eigen::ColPivHouseholderQR<Eigen::MatrixXd> qrl(Al);
    if (qrl.rank() == 2) {
        const Eigen::VectorXd c = qrl.solve(b);
        q.qx = c(0) / s;
        q.qy = c(1) / s;
        return q;
    }
    // Constant fallback: constrained at the datum, so Q_k == z_k.
    return q;
}

// -----------------------------------------------------------------------------
//  Preprocessing: non-finite filter + dedup
// -----------------------------------------------------------------------------
struct PrepareResult {
    std::vector<PipelinePoint> pts;
    size_t dropped_nonfinite{0};
    size_t dropped_duplicates{0};
};

PrepareResult prepare_samples(std::span<const PipelinePoint> in,
                              const ShepardConfig& cfg) {
    PrepareResult res;
    res.pts.reserve(in.size());
    const double tol = cfg.duplicate_tolerance;

    auto finite_pt = [](const PipelinePoint& p) {
        return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
    };

    if (!cfg.remove_duplicates) {
        for (const auto& p : in) {
            if (cfg.remove_nonfinite && !finite_pt(p)) {
                ++res.dropped_nonfinite;
                continue;
            }
            res.pts.push_back(p);
        }
        return res;
    }

    if (tol == 0.0) {
        // Exact coordinate identity (bitwise).
        std::unordered_map<uint64_t, std::vector<size_t>> seen;
        seen.reserve(in.size());
        auto hash_pair = [](double x, double y) {
            uint64_t a = 0, b = 0;
            static_assert(sizeof(double) == sizeof(uint64_t));
            std::memcpy(&a, &x, sizeof(a));
            std::memcpy(&b, &y, sizeof(b));
            uint64_t h = a * 0x9E3779B97F4A7C15ULL;
            h ^= b + 0x9E3779B97F4A7C15ULL + (h << 6) + (h >> 2);
            return h;
        };
        for (const auto& p : in) {
            if (cfg.remove_nonfinite && !finite_pt(p)) {
                ++res.dropped_nonfinite;
                continue;
            }
            bool dup = false;
            const uint64_t h = hash_pair(p.x, p.y);
            auto it = seen.find(h);
            if (it != seen.end()) {
                for (size_t j : it->second) {
                    if (res.pts[j].x == p.x && res.pts[j].y == p.y) {
                        dup = true;
                        break;
                    }
                }
            }
            if (dup) {
                ++res.dropped_duplicates;
                continue;
            }
            res.pts.push_back(p);
            seen[h].push_back(res.pts.size() - 1);
        }
        return res;
    }

    // Tolerance-based dedup with a spatial hash (cell size == tol).
    const double inv = 1.0 / tol;
    bool hash_ok = true;
    for (const auto& p : in) {
        if (!(std::isfinite(p.x) && std::isfinite(p.y))) continue;
        if (std::fabs(p.x * inv) > 1e15 || std::fabs(p.y * inv) > 1e15) {
            hash_ok = false;
            break;
        }
    }
    if (!hash_ok) {
        // Fallback: O(n^2) brute force.
        for (const auto& p : in) {
            if (cfg.remove_nonfinite && !finite_pt(p)) {
                ++res.dropped_nonfinite;
                continue;
            }
            bool dup = false;
            for (const auto& q : res.pts) {
                const double dx = p.x - q.x;
                const double dy = p.y - q.y;
                if (dx * dx + dy * dy < tol * tol) {
                    dup = true;
                    break;
                }
            }
            if (dup) ++res.dropped_duplicates;
            else res.pts.push_back(p);
        }
        return res;
    }

    struct CellKey {
        int64_t cx, cy;
        bool operator==(const CellKey& o) const noexcept { return cx == o.cx && cy == o.cy; }
    };
    struct CellHash {
        size_t operator()(const CellKey& k) const noexcept {
            uint64_t a = static_cast<uint64_t>(k.cx);
            uint64_t b = static_cast<uint64_t>(k.cy);
            uint64_t h = a * 0x9E3779B97F4A7C15ULL;
            h ^= b + 0x9E3779B97F4A7C15ULL + (h << 6) + (h >> 2);
            return static_cast<size_t>(h);
        }
    };
    std::unordered_map<CellKey, std::vector<size_t>, CellHash> grid;
    grid.reserve(in.size());
    for (const auto& p : in) {
        if (cfg.remove_nonfinite && !finite_pt(p)) {
            ++res.dropped_nonfinite;
            continue;
        }
        const int64_t cx = static_cast<int64_t>(std::floor(p.x * inv));
        const int64_t cy = static_cast<int64_t>(std::floor(p.y * inv));
        bool dup = false;
        for (int64_t ox = -1; ox <= 1 && !dup; ++ox) {
            for (int64_t oy = -1; oy <= 1 && !dup; ++oy) {
                auto it = grid.find(CellKey{cx + ox, cy + oy});
                if (it == grid.end()) continue;
                for (size_t j : it->second) {
                    const double dx = p.x - res.pts[j].x;
                    const double dy = p.y - res.pts[j].y;
                    if (dx * dx + dy * dy < tol * tol) {
                        dup = true;
                        break;
                    }
                }
            }
        }
        if (dup) {
            ++res.dropped_duplicates;
            continue;
        }
        res.pts.push_back(p);
        grid[CellKey{cx, cy}].push_back(res.pts.size() - 1);
    }
    return res;
}

} // namespace

double ModifiedShepard::Impl::evaluate(double x, double y) const {
    if (pts.empty()) return gs::core::kNoDataValue;
    if (!std::isfinite(x) || !std::isfinite(y)) return gs::core::kNoDataValue;

    const double sigma = cfg.smoothing;

    // candidate storage (thread_local to avoid per-call allocations)
    thread_local std::vector<size_t> cand;
    thread_local std::vector<double> ts;
    thread_local std::vector<size_t> t_idx;
    cand.clear();
    if (root >= 0) collect_contributors(root, x, y, cand);

    ts.clear();
    t_idx.clear();
    double max_t = 0.0;

    if (!cand.empty()) {
        ts.reserve(cand.size());
        t_idx.reserve(cand.size());
        for (size_t k : cand) {
            const auto& p = pts[k];
            const double dx = x - p.x;
            const double dy = y - p.y;
            const double d2 = dx * dx + dy * dy;
            if (sigma == 0.0 && d2 == 0.0) return p.z;   // exact reproduction at a datum
            const double d = std::sqrt(d2);
            const double r = rw[k];
            if (r <= d) continue;
            const double denom = r * (d + sigma);
            if (denom <= 0.0) continue;
            const double t = (r - d) / denom;
            if (t <= 0.0) continue;
            ts.push_back(t);
            t_idx.push_back(k);
            if (t > max_t) max_t = t;
        }
    }

    if (t_idx.empty() || max_t <= 0.0) {
        // Outside every weight radius: extend the nearest datum's quadratic.
        thread_local std::vector<HeapItem> nn;
        knn(x, y, 1, nn);
        if (nn.empty()) return gs::core::kNoDataValue;
        return eval_quad(nn.front().idx, x, y);
    }

    double sum_w = 0.0;
    double sum_wq = 0.0;
    const double inv_max = 1.0 / max_t;
    for (size_t i = 0; i < t_idx.size(); ++i) {
        const double w = (ts[i] * inv_max) * (ts[i] * inv_max);
        if (w <= 0.0) continue;
        sum_w += w;
        sum_wq += w * eval_quad(t_idx[i], x, y);
    }
    if (!(sum_w > 0.0)) {
        thread_local std::vector<HeapItem> nn2;
        knn(x, y, 1, nn2);
        if (nn2.empty()) return gs::core::kNoDataValue;
        return eval_quad(nn2.front().idx, x, y);
    }
    const double result = sum_wq / sum_w;
    return std::isfinite(result) ? result : gs::core::kNoDataValue;
}

// -----------------------------------------------------------------------------
//  ModifiedShepard public surface
// -----------------------------------------------------------------------------
ModifiedShepard::ModifiedShepard() = default;
ModifiedShepard::~ModifiedShepard() = default;
ModifiedShepard::ModifiedShepard(const ModifiedShepard&) = default;
ModifiedShepard& ModifiedShepard::operator=(const ModifiedShepard&) = default;
ModifiedShepard::ModifiedShepard(ModifiedShepard&&) noexcept = default;
ModifiedShepard& ModifiedShepard::operator=(ModifiedShepard&&) noexcept = default;
ModifiedShepard::ModifiedShepard(std::shared_ptr<const Impl> impl) noexcept
    : impl_(std::move(impl)) {}

Result<ModifiedShepard> ModifiedShepard::build(std::span<const PipelinePoint> samples,
                                               const ShepardConfig& cfg,
                                               JobContext& job) {
    if (!std::isfinite(cfg.smoothing) || cfg.smoothing < 0.0) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "smoothing must be finite and >= 0",
                                    "got " + std::to_string(cfg.smoothing));
    }
    if (cfg.nq == 0) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "nq must be >= 1", "got 0");
    }
    if (cfg.nw == 0) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "nw must be >= 1", "got 0");
    }
    if (!std::isfinite(cfg.duplicate_tolerance) || cfg.duplicate_tolerance < 0.0) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "duplicate_tolerance must be finite and >= 0",
                                    "got " + std::to_string(cfg.duplicate_tolerance));
    }
    if (job.is_cancelled()) {
        return gs::core::make_error(ErrorCode::Cancelled,
                                    "modified Shepard build cancelled");
    }

    PrepareResult prep = prepare_samples(samples, cfg);
    if (prep.pts.empty()) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "modified Shepard requires at least one valid sample",
                                    "input=" + std::to_string(samples.size()) +
                                        " dropped_nonfinite=" +
                                        std::to_string(prep.dropped_nonfinite) +
                                        " dropped_duplicates=" +
                                        std::to_string(prep.dropped_duplicates));
    }

    auto impl = std::make_shared<Impl>();
    impl->cfg = cfg;
    impl->pts = std::move(prep.pts);
    impl->stats.input_count = samples.size();
    impl->stats.output_count = impl->pts.size();
    impl->stats.dropped_nonfinite = prep.dropped_nonfinite;
    impl->stats.dropped_duplicates = prep.dropped_duplicates;

    const size_t n = impl->pts.size();
    impl->rw.assign(n, 0.0);
    impl->order.resize(n);
    for (size_t i = 0; i < n; ++i) impl->order[i] = i;
    impl->nodes.reserve(n);

    // Build KD-tree with placeholder max_rw, compute per-datum radii, refresh.
    impl->root = impl->build_node(0, n);
    if (job.is_cancelled()) {
        return gs::core::make_error(ErrorCode::Cancelled,
                                    "modified Shepard build cancelled");
    }

    const size_t nq = std::min(cfg.nq, n > 0 ? n - 1 : 0);
    const size_t nw = std::min(cfg.nw, n > 0 ? n - 1 : 0);
    const size_t kq = std::max(nq + 1, nw);

    impl->quads.resize(n);
    thread_local std::vector<HeapItem> hits;
    thread_local std::vector<HeapItem> neigh;

    for (size_t k = 0; k < n; ++k) {
        if ((k & 0x3FFu) == 0u && job.is_cancelled()) {
            return gs::core::make_error(ErrorCode::Cancelled,
                                        "modified Shepard build cancelled");
        }
        impl->knn(impl->pts[k].x, impl->pts[k].y, std::min(kq + 1, n), hits);

        // Weight radius: distance to the nw-th nearest OTHER datum.
        double r = 0.0;
        size_t cnt_other = 0;
        for (const auto& h : hits) {
            if (h.idx == k) continue;
            ++cnt_other;
            r = std::sqrt(h.d2);
            if (cnt_other >= nw) break;
        }
        if (nw == 0) r = 0.0;
        impl->rw[k] = r;

        // Fit neighbourhood: the nq nearest OTHER data, plus R_q from the
        // (nq + 1)-th nearest other datum when available.
        neigh.clear();
        double rq_radius = 0.0;
        for (const auto& h : hits) {
            if (h.idx == k) continue;
            if (neigh.size() < nq) {
                neigh.push_back(h);
            } else {
                rq_radius = std::sqrt(h.d2);
                break;
            }
        }
        // GW-ADAPT (Gridding Studio e88128d, opt-in Surfer options)
        if (cfg.rq_mode == ShepardRqMode::Surfer && !neigh.empty()) {
            rq_radius = 1.01 * std::sqrt(neigh.back().d2);
        }
        impl->quads[k] = fit_local_quadratic(impl->pts, k, neigh, rq_radius, cfg.smoothing);
        if ((k & 0xFFu) == 0xFFu) {
            job.report_progress(n > 0 ? 0.5 * static_cast<double>(k + 1) / static_cast<double>(n)
                                      : 0.5,
                                "shepard_fit");
        }
    }

    // Refresh subtree max_rw values (post-order over nodes; children ids are
    // always greater than? No: build_node allocates parent before children,
    // so iterate in reverse order to visit children before parents).
    for (size_t i = impl->nodes.size(); i-- > 0;) {
        impl->refresh_max_rw(static_cast<int>(i));
    }
    job.report_progress(1.0, "shepard_fit");
    return ModifiedShepard(std::shared_ptr<const Impl>(std::move(impl)));
}

bool ModifiedShepard::empty() const noexcept {
    return !impl_ || impl_->pts.empty();
}

size_t ModifiedShepard::size() const noexcept {
    return impl_ ? impl_->pts.size() : 0;
}

const ShepardStats& ModifiedShepard::stats() const noexcept {
    static const ShepardStats kEmpty{};
    return impl_ ? impl_->stats : kEmpty;
}

const std::vector<PipelinePoint>& ModifiedShepard::points() const noexcept {
    static const std::vector<PipelinePoint> kEmpty;
    return impl_ ? impl_->pts : kEmpty;
}

const ShepardConfig& ModifiedShepard::config() const noexcept {
    static const ShepardConfig kDefault{};
    return impl_ ? impl_->cfg : kDefault;
}

double ModifiedShepard::evaluate(double x, double y) const noexcept {
    if (!impl_) return gs::core::kNoDataValue;
    return impl_->evaluate(x, y);
}

Result<void> ModifiedShepard::evaluate(std::span<const Point2D> query,
                                       std::span<double> out,
                                       JobContext& job) const {
    if (query.size() != out.size()) {
        return gs::core::make_unexpected(
            ErrorCode::InvalidArgument,
            "evaluate: query and out spans must have equal size",
            "query=" + std::to_string(query.size()) +
                " out=" + std::to_string(out.size()));
    }
    if (!impl_) {
        for (double& v : out) v = gs::core::kNoDataValue;
        return gs::core::ok_result();
    }
    for (size_t i = 0; i < query.size(); ++i) {
        if ((i & 0x3FFu) == 0u && job.is_cancelled()) {
            return gs::core::make_error(ErrorCode::Cancelled,
                                        "modified Shepard evaluate cancelled");
        }
        out[i] = impl_->evaluate(query[i].x, query[i].y);
        if ((i & 0xFFu) == 0xFFu) {
            job.report_progress(query.empty() ? 1.0
                                              : static_cast<double>(i + 1) /
                                                    static_cast<double>(query.size()),
                                "shepard_evaluate");
        }
    }
    job.report_progress(1.0, "shepard_evaluate");
    return gs::core::ok_result();
}

Result<Grid2D> ModifiedShepard::grid(const GridGeometry& geom,
                                     JobContext& job) const {
    if (!geom.is_valid()) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "grid: invalid GridGeometry");
    }
    const auto node_count = geom.checked_node_count();
    if (!node_count) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "grid: node count overflows uint64");
    }
    if (!impl_) {
        return gs::core::make_error(ErrorCode::InvalidArgument,
                                    "grid: modified Shepard model is empty");
    }
    if (job.is_cancelled()) {
        return gs::core::make_error(ErrorCode::Cancelled,
                                    "modified Shepard grid cancelled");
    }

    Grid2D g;
    g.geom = geom;
    g.z.assign(static_cast<size_t>(*node_count), gs::core::kNoDataValue);
    const double dx = geom.dx();
    const double dy = geom.dy();

    auto run_res = detail::parallel_for_row_chunks(
        geom.rows, geom.cols, &job, "shepard_grid",
        [&](uint64_t r0, uint64_t r1, JobContext& jc) {
            for (uint64_t r = r0; r < r1; ++r) {
                if (jc.is_cancelled()) return;
                const double y = geom.ymin + static_cast<double>(r) * dy;
                const size_t row_off = static_cast<size_t>(r) * static_cast<size_t>(geom.cols);
                for (uint64_t c = 0; c < geom.cols; ++c) {
                    const double x = geom.xmin + static_cast<double>(c) * dx;
                    g.z[row_off + static_cast<size_t>(c)] = impl_->evaluate(x, y);
                }
            }
        });
    if (!run_res) return run_res.error();
    g.recompute_extents();
    return g;
}

Result<Grid2D> grid_modified_shepard(std::span<const PipelinePoint> samples,
                                     const GridGeometry& geom,
                                     const ShepardConfig& cfg,
                                     JobContext& job) {
    auto model = ModifiedShepard::build(samples, cfg, job);
    if (!model) return model.error();
    return model->grid(geom, job);
}

} // namespace gs::gridding
