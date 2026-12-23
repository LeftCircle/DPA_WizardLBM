#pragma once

#include <cstddef>
#include <memory>
#include <vector>

namespace dpa_lbm::cuda {

// True if the CUDA runtime reports a CUDA device. No CUDA headers are
// needed by callers of this host-only API.
bool device_available() noexcept;

// Unforced periodic D2Q9 BGK in double precision, with lattice dt = dx = 1.
// Owns device state on the CUDA device current at construction. Each
// instance has its own stream and buffers. Calls on one instance must not
// be made concurrently.
class PeriodicD2Q9 {
public:
    // Extents must be positive; tau must be finite and at least 0.51.
    PeriodicD2Q9(int nx, int ny, double tau);
    ~PeriodicD2Q9();

    PeriodicD2Q9(const PeriodicD2Q9&) = delete;
    PeriodicD2Q9& operator=(const PeriodicD2Q9&) = delete;

    // Upload initial/restart populations, q + 9 * (x + nx * y). Rejects
    // non-finite values; otherwise copies the supplied populations exactly.
    // A successful upload initializes the density and velocity fields.
    void upload(const std::vector<double>& populations);

    // Enqueue steps on this object's stream without host transfers. Call
    // synchronize() or one of the downloads to surface execution errors.
    // After upload, step(0) is a no-op.
    void step(std::size_t count = 1);
    void synchronize() const;

    // Blocking snapshots. Populations use the same host order as upload().
    // Moment vectors must be distinct and are indexed by x + nx * y.
    std::vector<double> download_populations() const;
    void download_moments(std::vector<double>& rho,
                          std::vector<double>& ux,
                          std::vector<double>& uy) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace dpa_lbm::cuda
