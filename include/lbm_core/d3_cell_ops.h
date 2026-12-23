#pragma once

#include "periodic_cell_ops.h"

namespace dpa_lbm::cell_ops {

inline constexpr int d3q19_size = 19;
inline constexpr int d3q19_rest = 9;
inline constexpr int d3q27_size = 27;
inline constexpr int d3q27_rest = 13;

template<class Real>
struct Direction3 {
    int x, y, z;
    Real weight;
};

// Tensor product of D1Q3 in [-1,0,+1] order, with x fastest.
// q = (cx+1) + 3*(cy+1) + 9*(cz+1); opposite(q) = 26-q.
template<class Real>
LBM_HOST_DEVICE constexpr Direction3<Real> d3q27_direction(int q) noexcept {
    const int x = q % 3 - 1, y = (q / 3) % 3 - 1, z = q / 9 - 1;
    const int nonzero = (x != 0) + (y != 0) + (z != 0);
    const Real w = nonzero == 0 ? Real(8)/Real(27)
                 : nonzero == 1 ? Real(2)/Real(27)
                 : nonzero == 2 ? Real(1)/Real(54) : Real(1)/Real(216);
    return {x, y, z, w};
}

// Same lexicographic order as D3Q27 with the eight body diagonals removed.
// Rest is 9 and the opposite of q is 18-q.
template<class Real>
LBM_HOST_DEVICE constexpr Direction3<Real> d3q19_direction(int q) noexcept {
    const int layer = q < 5 ? -1 : (q < 14 ? 0 : 1);
    const int i = layer < 0 ? q : (layer == 0 ? q - 5 : q - 14);
    // Outer z layers are the five-point cross in the XY plane.
    const int xy = layer == 0 ? i : (i < 2 ? 2*i+1 : (i == 2 ? 4 : 2*i-1));
    const int x = xy % 3 - 1, y = xy / 3 - 1;
    const int nonzero = (x != 0) + (y != 0) + (layer != 0);
    const Real w = nonzero == 0 ? Real(1)/Real(3)
                 : nonzero == 1 ? Real(1)/Real(18) : Real(1)/Real(36);
    return {x, y, layer, w};
}

template<int Q, class Real>
LBM_HOST_DEVICE constexpr Direction3<Real> d3_direction(int q) noexcept {
    static_assert(Q == d3q19_size || Q == d3q27_size, "Unsupported 3D stencil");
    if constexpr (Q == d3q19_size) return d3q19_direction<Real>(q);
    else return d3q27_direction<Real>(q);
}

template<class Real>
struct Moments3 {
    Real rho, ux, uy, uz;
};

template<int Q, class Real>
LBM_HOST_DEVICE constexpr Moments3<Real> moments_d3(const Real* f) noexcept {
    Real rho = 0, mx = 0, my = 0, mz = 0;
    for (int q = 0; q < Q; ++q) {
        const auto c = d3_direction<Q, Real>(q);
        rho += f[q];
        mx += c.x*f[q]; my += c.y*f[q]; mz += c.z*f[q];
    }
    if (rho == Real(0)) return {rho, Real(0), Real(0), Real(0)};
    return {rho, mx/rho, my/rho, mz/rho};
}

// Isothermal second-order equilibrium, fixed dx=dt=1 and c_s^2=1/3.
template<class Real>
LBM_HOST_DEVICE constexpr Real equilibrium_d3(
    Moments3<Real> m, Direction3<Real> c) noexcept {
    const Real cu = c.x*m.ux + c.y*m.uy + c.z*m.uz;
    const Real u2 = m.ux*m.ux + m.uy*m.uy + m.uz*m.uz;
    return c.weight*m.rho*(Real(1) + Real(3)*cu + Real(4.5)*cu*cu - Real(1.5)*u2);
}

// Keep the original D3Q27 helpers available to existing callers.
template<class Real>
LBM_HOST_DEVICE constexpr Moments3<Real> moments_d3q27(const Real* f) noexcept {
    return moments_d3<d3q27_size>(f);
}

template<class Real>
LBM_HOST_DEVICE constexpr Real equilibrium_d3q27(Moments3<Real> m, Direction3<Real> c) noexcept {
    return equilibrium_d3(m, c);
}

} // namespace dpa_lbm::cell_ops
