#pragma once

// Keep this header independent of allocation, host-only containers and launch
// mechanics. Both the OpenMP solver and CUDA kernels use the same cell math.
#ifndef LBM_HOST_DEVICE
#  if defined(__CUDACC__)
#    define LBM_HOST_DEVICE __host__ __device__
#  else
#    define LBM_HOST_DEVICE
#  endif
#endif

namespace dpa_lbm::cell_ops {

template<class Real>
struct D2Q9 {
    int cx[9];
    int cy[9];
    Real w[9];
};

template<class Real>
LBM_HOST_DEVICE constexpr D2Q9<Real> d2q9() noexcept {
    constexpr Real axis = Real(1) / Real(9);
    constexpr Real diagonal = Real(1) / Real(36);
    return {{0, 1, 0, -1, 0, 1, -1, -1, 1},
            {0, 0, 1, 0, -1, 1, 1, -1, -1},
            {Real(4) / Real(9), axis, axis, axis, axis,
             diagonal, diagonal, diagonal, diagonal}};
}

template<class Real>
struct Moments2 {
    Real rho, ux, uy;
};

template<class Real>
LBM_HOST_DEVICE constexpr Moments2<Real> moments_d2q9(
    const Real* f, const D2Q9<Real>& s) noexcept {
    Real rho = Real(0);
    Real xp = Real(0), xm = Real(0), yp = Real(0), ym = Real(0);
    for (int q = 0; q < 9; ++q) {
        const Real fq = f[q];
        rho += fq;
        if (s.cx[q] > 0) xp += fq;
        if (s.cx[q] < 0) xm += fq;
        if (s.cy[q] > 0) yp += fq;
        if (s.cy[q] < 0) ym += fq;
    }
    if (rho == Real(0)) return {rho, Real(0), Real(0)};
    return {rho, (xp - xm) / rho, (yp - ym) / rho};
}

template<class Real>
LBM_HOST_DEVICE constexpr Real equilibrium_2d(
    Real rho, Real ux, Real uy, Real cx, Real cy, Real weight,
    Real cs2, Real inv_cs2, Real inv_cs4) noexcept {
    // Keep the host equilibrium's tensor expansion, including configurable c_s.
    const Real skew = (ux * uy) * (cx * cy);
    const Real second = (ux * ux) * (cx * cx - cs2) + skew + skew
                        + (uy * uy) * (cy * cy - cs2);
    const Real cu = cx * ux + cy * uy;
    return weight * rho *
           (Real(1) + cu * inv_cs2 + second * Real(0.5) * inv_cs4);
}

template<class Real>
LBM_HOST_DEVICE constexpr Real equilibrium_d2q9(
    Real rho, Real ux, Real uy, int cx, int cy, Real weight,
    Real inv_cs2, Real inv_cs4) noexcept {
    return equilibrium_2d(rho, ux, uy, Real(cx), Real(cy), weight,
                          Real(1) / inv_cs2, inv_cs2, inv_cs4);
}

template<class Real>
LBM_HOST_DEVICE constexpr Real bgk(Real f, Real feq, Real omega) noexcept {
    return f - omega * (f - feq);
}

// Precondition: extent is positive.
LBM_HOST_DEVICE constexpr int wrap(int coordinate, int extent) noexcept {
    const int remainder = coordinate % extent;
    return remainder < 0 ? remainder + extent : remainder;
}

} // namespace dpa_lbm::cell_ops
