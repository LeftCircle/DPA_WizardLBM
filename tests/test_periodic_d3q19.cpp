#include "catch_helpers.h"
#include "periodic_d3q19.h"

#include <array>
#include <cmath>
#include <set>

using namespace dpa_lbm;
using namespace dpa_lbm::cell_ops;

namespace {
constexpr int nx=7, ny=6, nz=5, qn=d3q19_size;
std::size_t index(int x,int y,int z,int q=0) { return q + qn*(x + nx*(y + ny*z)); }
std::vector<double> rest() {
    std::vector<double> f(nx*ny*nz*qn);
    for (std::size_t i=0;i<f.size();++i) f[i]=d3q19_direction<double>(i%qn).weight;
    return f;
}
bool near(double a,double b,double tol=1e-12) { return std::abs(a-b)<tol; }
}

TEST_CASE("D3Q19 has six axes, twelve face diagonals and no body diagonals", "[d3q19]") {
    std::array<int,4> histogram{};
    std::set<std::array<int,3>> unique;
    double sum=0, second[3][3]{}, fourth[3][3][3][3]{};
    for (int q=0;q<qn;++q) {
        const auto c=d3q19_direction<double>(q), opp=d3q19_direction<double>(18-q);
        CHECK(c.x==-opp.x); CHECK(c.y==-opp.y); CHECK(c.z==-opp.z);
        CHECK(c.weight==opp.weight);
        CHECK(unique.insert({c.x,c.y,c.z}).second);
        const int k=c.x*c.x+c.y*c.y+c.z*c.z;
        REQUIRE(k<=2);
        ++histogram[k];
        CHECK(near(c.weight,k==0 ? 1./3 : k==1 ? 1./18 : 1./36));
        sum+=c.weight;
        int v[]{c.x,c.y,c.z};
        for (int a=0;a<3;++a) for (int b=0;b<3;++b) {
            second[a][b]+=c.weight*v[a]*v[b];
            for (int d=0;d<3;++d) for(int e=0;e<3;++e)
                fourth[a][b][d][e]+=c.weight*v[a]*v[b]*v[d]*v[e];
        }
    }
    CHECK((histogram==std::array<int,4>{1,6,12,0}));
    CHECK(near(sum,1.));
    for (int a=0;a<3;++a) for (int b=0;b<3;++b) {
        CHECK(near(second[a][b],a==b ? 1./3 : 0.));
        for (int d=0;d<3;++d) for(int e=0;e<3;++e) {
            const double expected=((a==b && d==e)+(a==d && b==e)+(a==e && b==d))/9.;
            CHECK(near(fourth[a][b][d][e],expected));
        }
    }

    const Moments3<double> target{1.2, .018, -.02, .011};
    std::array<double,qn> f{};
    for (int q=0;q<qn;++q) f[q]=equilibrium_d3(target,d3q19_direction<double>(q));
    const auto m=moments_d3<qn>(f.data());
    CHECK(near(m.rho,target.rho)); CHECK(near(m.ux,target.ux));
    CHECK(near(m.uy,target.uy)); CHECK(near(m.uz,target.uz));
}

TEST_CASE("D3Q19 keeps rest and wraps XY XZ and YZ face diagonals", "[d3q19]") {
    PeriodicD3Q19 s(nx,ny,nz,2.);
    const auto baseline=rest();
    s.upload(baseline); s.step(8);
    const auto uniform=s.download_populations();
    for (std::size_t i=0;i<uniform.size();++i) REQUIRE(near(uniform[i],baseline[i]));

    auto seed=baseline, expected=baseline;
    constexpr double delta=.002;
    for (int q : {0,1,5,13,17,18}) seed[index(nx-1,ny-1,nz-1,q)]+=delta;
    seed[index(nx-1,ny-1,nz-1,d3q19_rest)]-=6*delta;
    expected[index(nx-1,0,0,18)]+=delta/2;
    expected[index(0,ny-1,0,17)]+=delta/2;
    expected[index(0,0,nz-1,13)]+=delta/2;
    expected[index(nx-1,ny-2,nz-2,0)]+=delta/2;
    expected[index(nx-2,ny-1,nz-2,1)]+=delta/2;
    expected[index(nx-2,ny-2,nz-1,5)]+=delta/2;
    expected[index(nx-1,ny-1,nz-1,d3q19_rest)]-=3*delta;
    s.upload(seed); s.step();
    const auto got=s.download_populations();
    for (std::size_t i=0;i<got.size();++i) REQUIRE(near(got[i],expected[i]));
}

TEST_CASE("D3Q19 conserves mass and signed momentum for 100 periodic steps", "[d3q19]") {
    PeriodicD3Q19 s(nx,ny,nz,.9);
    auto seed=rest();
    seed[index(3,2,1,18)]+=.004;
    const auto measure=[&] {
        std::array<double,4> a{};
        for(const auto m:s.download_moments()) {
            REQUIRE(std::isfinite(m.rho)); REQUIRE(m.rho>0);
            REQUIRE(std::isfinite(m.ux)); REQUIRE(std::isfinite(m.uy)); REQUIRE(std::isfinite(m.uz));
            a[0]+=m.rho; a[1]+=m.rho*m.ux; a[2]+=m.rho*m.uy; a[3]+=m.rho*m.uz;
        }
        return a;
    };
    s.upload(seed);
    const auto before=measure();
    s.step(100);
    const auto after=measure();
    for (int i=0;i<4;++i) CHECK(near(before[i],after[i],1e-10));
}
