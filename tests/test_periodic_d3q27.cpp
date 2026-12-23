#include "catch_helpers.h"
#include "periodic_d3q27.h"

#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>

using namespace dpa_lbm;
using namespace dpa_lbm::cell_ops;

namespace {
constexpr int nx=7, ny=6, nz=5, qn=27;
std::size_t index(int x,int y,int z,int q=0) { return q + qn*(x + nx*(y + ny*z)); }
std::vector<double> rest() {
    std::vector<double> f(nx*ny*nz*qn);
    for (std::size_t i=0;i<f.size();++i) f[i]=d3q27_direction<double>(i%qn).weight;
    return f;
}
bool near(double a,double b,double tol=1e-12) { return std::abs(a-b)<tol; }
}

TEST_CASE("D3Q27 weights and equilibrium recover the expected moments", "[d3q27]") {
    double sum = 0;
    double second[3][3]{};
    for (int q=0;q<qn;++q) {
        auto c=d3q27_direction<double>(q), opposite=d3q27_direction<double>(26-q);
        CHECK(c.x == -opposite.x);
        CHECK(c.y == -opposite.y);
        CHECK(c.z == -opposite.z);
        CHECK(c.weight == opposite.weight);
        sum+=c.weight;
        int v[]{c.x,c.y,c.z};
        for (int a=0;a<3;++a) for (int b=0;b<3;++b) second[a][b]+=c.weight*v[a]*v[b];
    }
    CHECK(near(sum,1.));
    for (int a=0;a<3;++a) for (int b=0;b<3;++b) CHECK(near(second[a][b], a==b ? 1./3 : 0.));
    const Moments3<double> target{1.2, .018, -.02, .011};
    std::array<double,qn> f{};
    for (int q=0;q<qn;++q) f[q]=equilibrium_d3q27(target,d3q27_direction<double>(q));
    const auto m=moments_d3q27(f.data());
    CHECK(near(m.rho,target.rho)); CHECK(near(m.ux,target.ux));
    CHECK(near(m.uy,target.uy)); CHECK(near(m.uz,target.uz));
}

TEST_CASE("D3Q27 keeps a uniform field and wraps an exact body diagonal", "[d3q27]") {
    PeriodicD3Q27 solver(nx,ny,nz,2.);
    const auto b=rest();
    solver.upload(b);
    solver.step(8);
    auto got=solver.download_populations();
    for (std::size_t i=0;i<b.size();++i) REQUIRE(near(got[i],b[i]));

    auto seed=b;
    constexpr double pulse=.002;
    seed[index(nx-1,ny-1,nz-1,26)]+=pulse;
    seed[index(nx-1,ny-1,nz-1,0)]+=pulse;
    seed[index(nx-1,ny-1,nz-1,d3q27_rest)]-=2*pulse;
    solver.upload(seed);
    solver.step();
    auto expected=b;
    expected[index(0,0,0,26)]+=pulse/2;
    expected[index(nx-2,ny-2,nz-2,0)]+=pulse/2;
    expected[index(nx-1,ny-1,nz-1,d3q27_rest)]-=pulse;
    got=solver.download_populations();
    for (std::size_t i=0;i<expected.size();++i) REQUIRE(near(got[i],expected[i]));
}

TEST_CASE("D3Q27 periodic CPU preserves mass and signed momentum", "[d3q27]") {
    PeriodicD3Q27 solver(nx,ny,nz,.9);
    auto f=rest();
    f[index(2,3,4,26)]+=.004;
    solver.upload(f);
    auto total=[&]{
        std::array<double,4> sum{};
        for (auto m: solver.download_moments()) {
            REQUIRE(std::isfinite(m.rho)); REQUIRE(m.rho>0);
            REQUIRE(std::isfinite(m.ux)); REQUIRE(std::isfinite(m.uy)); REQUIRE(std::isfinite(m.uz));
            sum[0]+=m.rho; sum[1]+=m.rho*m.ux; sum[2]+=m.rho*m.uy; sum[3]+=m.rho*m.uz;
        }
        return sum;
    };
    const auto before=total();
    solver.step(100);
    const auto after=total();
    for (int a=0;a<4;++a) CHECK(near(before[a],after[a],1e-10));
}

TEST_CASE("D3Q27 CPU validates setup and population uploads", "[d3q27]") {
    CHECK_THROWS_AS(PeriodicD3Q27(1,1,0,2.),std::invalid_argument);
    CHECK_THROWS_AS(PeriodicD3Q27(1,1,1,.5),std::invalid_argument);
    PeriodicD3Q27 s(1,1,1,2.);
    CHECK_THROWS_AS(s.step(),std::logic_error);
    CHECK_THROWS_AS(s.upload({1.}),std::invalid_argument);
    std::vector<double> f(qn);
    f[0]=std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS_AS(s.upload(f),std::invalid_argument);
    f[0]=0.;
    s.upload(f);
    s.step(0);
    CHECK(s.download_populations()==f);
}
