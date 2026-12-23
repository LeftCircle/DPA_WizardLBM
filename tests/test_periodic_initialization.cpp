#include "catch_helpers.h"
#include "lbm_substeps.h"

#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <array>
#include <cmath>
#include <memory>

namespace {
using namespace dpa_lbm;
using Catch::Matchers::WithinAbs;

constexpr int nx = 5;
constexpr int ny = 4;
constexpr int nq = LBMd2q9::N_LATTICE_POSITIONS;
using Cell = std::array<double, nq>;
using Grid = std::array<std::array<Cell, nx>, ny>;

constexpr std::array<int, nq> cx{0, 1, 0, -1, 0, 1, -1, -1, 1};
constexpr std::array<int, nq> cy{0, 0, 1, 0, -1, 1, 1, -1, -1};
constexpr Cell weight{
    4.0/9.0, 1.0/9.0, 1.0/9.0, 1.0/9.0, 1.0/9.0,
    1.0/36.0, 1.0/36.0, 1.0/36.0, 1.0/36.0,
};
constexpr double tau = 0.9;
constexpr double tol = 1e-12;

struct Moments {
    double rho = 0.0;
    double mx = 0.0;
    double my = 0.0;
};

Moments reduce(const Cell& f)
{
    Moments result;
    for (int q = 0; q < nq; ++q) {
        result.rho += f[q];
        result.mx += cx[q] * f[q];
        result.my += cy[q] * f[q];
    }
    return result;
}

LBMDataPtr make_data(const Grid& populations)
{
    auto data = std::make_shared<LBMData>(nx, ny, nq);
    for (int y = 0; y < ny; ++y) {
        for (int x = 0; x < nx; ++x) {
            data->set_acceleration(x, y, {0.0, 0.0});
            for (int q = 0; q < nq; ++q) {
                data->set_f(x, y, q, populations[y][x][q]);
            }
        }
    }
    return data;
}

Grid seed()
{
    Grid f{};
    for (auto& row : f) {
        row.fill(weight);
    }
    // Non-equilibrium corner, with distinct signed momentum in X and Y.
    f[ny - 1][nx - 1][0] -= 0.03;
    f[ny - 1][nx - 1][5] += 0.02;
    f[ny - 1][nx - 1][8] += 0.01;
    return f;
}

// Reference for one dt=1, unforced BGK step. This uses the scalar
// equilibrium formula and pulls populations independently of solver code.
Grid reference_step(const Grid& initial)
{
    Grid out{};
    for (int y = 0; y < ny; ++y) {
        for (int x = 0; x < nx; ++x) {
            for (int q = 0; q < nq; ++q) {
                const auto& src = initial[(y - cy[q] + ny) % ny][(x - cx[q] + nx) % nx];
                const auto m = reduce(src);
                const double ux = m.mx / m.rho;
                const double uy = m.my / m.rho;
                const double cu = cx[q] * ux + cy[q] * uy;
                const double feq = weight[q] * m.rho
                    * (1 + 3 * cu + 4.5 * cu * cu - 1.5 * (ux * ux + uy * uy));
                out[y][x][q] = src[q] - (src[q] - feq) / tau;
            }
        }
    }
    return out;
}
} // namespace

TEST_CASE("D2Q9 moment initialization preserves explicit populations", "[lbm][periodic]")
{
    const Grid initial = seed();
    auto data = make_data(initial);
    auto lattice = std::make_shared<LBMd2q9>(1.0, tau);
    MomentUpdatePeriodicD2Q9(lattice, data).solve();

    for (int y = 0; y < ny; ++y) {
        for (int x = 0; x < nx; ++x) {
            CAPTURE(x, y);
            const auto m = reduce(initial[y][x]);
            CHECK_THAT(data->get_density(x, y), WithinAbs(m.rho, tol));
            CHECK_THAT(data->velocity(x, y).X(), WithinAbs(m.mx / m.rho, tol));
            CHECK_THAT(data->velocity(x, y).Y(), WithinAbs(m.my / m.rho, tol));
            for (int q = 0; q < nq; ++q) {
                CAPTURE(q);
                CHECK(data->get_f(x, y, q) == initial[y][x][q]);
            }
        }
    }
}

TEST_CASE("Periodic propagation wraps a diagonal across both axes", "[lbm][periodic]")
{
    auto data = make_data(Grid{});
    auto lattice = std::make_shared<LBMd2q9>(1.0, tau);
    for (int y = 0; y < ny; ++y) {
        for (int x = 0; x < nx; ++x) {
            for (int q = 0; q < nq; ++q) {
                data->set_fstar(x, y, q, 0.0);
            }
        }
    }
    data->set_fstar(nx - 1, ny - 1, 5, 0.25); // (+1, +1)
    data->set_fstar(0, 0, 7, 0.125); // (-1, -1)

    PeriodicPropagation(lattice, data).solve();

    for (int y = 0; y < ny; ++y) {
        for (int x = 0; x < nx; ++x) {
            for (int q = 0; q < nq; ++q) {
                CAPTURE(x, y, q);
                double expected = 0.0;
                if (x == 0 && y == 0 && q == 5) expected = 0.25;
                if (x == nx - 1 && y == ny - 1 && q == 7) expected = 0.125;
                CHECK(data->get_f(x, y, q) == expected);
            }
        }
    }
}

TEST_CASE("One unforced periodic BGK step matches a scalar reference", "[lbm][periodic]")
{
    const Grid initial = seed();
    const Grid expected = reference_step(initial);
    auto data = make_data(initial);
    auto lattice = std::make_shared<LBMd2q9>(1.0, tau);
    auto equilibrium = std::make_shared<LBM_EquilibriumFunction>();
    auto moments = std::make_shared<MomentUpdatePeriodicD2Q9>(lattice, data);
    moments->solve();
    SolverSystem step(
        std::make_shared<LocalCollision>(lattice, data, equilibrium),
        std::make_shared<PeriodicPropagation>(lattice, data), moments);
    step.solve();

    Moments total;
    Moments start;
    for (int y = 0; y < ny; ++y) {
        for (int x = 0; x < nx; ++x) {
            CAPTURE(x, y);
            const auto target = reduce(expected[y][x]);
            const auto input = reduce(initial[y][x]);
            start.rho += input.rho;
            start.mx += input.mx;
            start.my += input.my;

            const double rho = data->get_density(x, y);
            const auto u = data->velocity(x, y);
            REQUIRE(std::isfinite(rho));
            REQUIRE(rho > 0);
            CHECK_THAT(rho, WithinAbs(target.rho, tol));
            CHECK_THAT(u.X(), WithinAbs(target.mx / target.rho, tol));
            CHECK_THAT(u.Y(), WithinAbs(target.my / target.rho, tol));
            total.rho += rho;
            total.mx += rho * u.X();
            total.my += rho * u.Y();
            for (int q = 0; q < nq; ++q) {
                CAPTURE(q);
                CHECK_THAT(data->get_f(x, y, q), WithinAbs(expected[y][x][q], tol));
            }
        }
    }
    CHECK_THAT(total.rho, WithinAbs(start.rho, tol));
    CHECK_THAT(total.mx, WithinAbs(start.mx, tol));
    CHECK_THAT(total.my, WithinAbs(start.my, tol));
}
