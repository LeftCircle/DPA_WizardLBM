// Periodic D2Q9 DOP solver. State is owned by the DOP object's Geometry data.
#include "lbm_substeps.h"

#include <SIM/SIM_Engine.h>
#include <SIM/SIM_Error.h>
#include <SIM/SIM_Geometry.h>
#include <SIM/SIM_SingleSolver.h>
#include <SIM/SIM_OptionsUser.h>
#include <SIM/SIM_Object.h>
#include <SIM/SIM_DopDescription.h>
#include <SIM/SIM_PRMShared.h>
#include <SIM/SIM_Utils.h>
#include <GU/GU_Detail.h>
#include <GU/GU_DetailHandle.h>
#include <GA/GA_Attribute.h>
#include <GA/GA_Handle.h>
#include <GA/GA_Iterator.h>
#include <PRM/PRM_Include.h>
#include <UT/UT_DSOVersion.h>
#include <UT/UT_IStream.h>
#include <UT/UT_WorkBuffer.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <iomanip>
#include <limits>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {
constexpr char initialStateName[] = "LBMInitialState";
constexpr int populationCount = dpa_lbm::LBMd2q9::N_LATTICE_POSITIONS;

const GA_Attribute *findScalarPointAttribute(
    const GU_Detail &geometry, const char *name, GA_StorageClass storage)
{
    const auto *attr = geometry.findPointAttribute(name);
    return attr && attr->getStorageClass() == storage && attr->getTupleSize() == 1
        && !attr->getIsArray() ? attr : nullptr;
}

// Match by explicit grid coordinates, never point order or positions. The
// candidate lattice is private until validation and moment reconstruction finish.
std::string readInitialPopulations(const GU_Detail &geometry, dpa_lbm::LBMData &candidate)
{
    const int nx = candidate.dimension(0);
    const int ny = candidate.dimension(1);
    const auto cellCount = static_cast<std::size_t>(nx) * ny;
    if (geometry.getNumPoints() != static_cast<GA_Size>(cellCount))
        return "LBMInitialState must contain Grid Width times Grid Height points.";

    const GA_ROHandleID gridX(findScalarPointAttribute(geometry, "grid_x", GA_STORECLASS_INT));
    const GA_ROHandleID gridY(findScalarPointAttribute(geometry, "grid_y", GA_STORECLASS_INT));
    if (!gridX.isValid() || !gridY.isValid())
        return "LBMInitialState requires scalar integer point attributes grid_x and grid_y.";

    std::array<GA_ROHandleD, populationCount> populations;
    for (int q = 0; q < populationCount; ++q) {
        const auto name = std::string("f") + std::to_string(q);
        populations[q].bind(findScalarPointAttribute(geometry, name.c_str(), GA_STORECLASS_FLOAT));
        if (!populations[q].isValid())
            return "LBMInitialState requires scalar float point attribute " + name + ".";
    }

    std::vector<unsigned char> seen(cellCount, 0);
    for (GA_Iterator it(geometry.getPointRange()); !it.atEnd(); ++it) {
        const GA_Offset pt = *it;
        const auto x = gridX.get(pt);
        const auto y = gridY.get(pt);
        if (x < 0 || y < 0 || x >= nx || y >= ny)
            return "LBMInitialState contains grid coordinates outside the configured grid.";
        const auto index = static_cast<std::size_t>(y) * nx + x;
        if (seen[index])
            return "LBMInitialState contains duplicate grid coordinates.";
        seen[index] = 1;

        double rho = 0.0;
        for (int q = 0; q < populationCount; ++q) {
            const double f = populations[q].get(pt);
            if (!std::isfinite(f))
                return "LBMInitialState contains a non-finite population.";
            candidate.set_f(static_cast<int>(x), static_cast<int>(y), q, f);
            rho += f;
        }
        if (!std::isfinite(rho) || rho <= 0.0)
            return "LBMInitialState requires positive, finite density (sum of f0 through f8) in every cell.";
    }
    return {};
}

class SIM_LBMData : public SIM_Geometry {
public:
    bool initialized() const { return bool(data); }
    std::string initialize(int nx, int ny, double rho, double ux, double uy, double tau,
                           double rate, double spacing, double bump, const SIM_Geometry *initialState)
    {
        auto candidate = std::make_shared<dpa_lbm::LBMData>(nx, ny, populationCount);
        for (int y=0; y<ny; ++y) for (int x=0; x<nx; ++x)
            candidate->set_acceleration(x,y,pba::vec2d(0,0));

        auto lattice=std::make_shared<dpa_lbm::LBMd2q9>(1.0,tau);
        if (initialState) {
            {
                // Keep the const SIM geometry locked only while reading its point attributes.
                const SIM_GeometryAutoReadLock lock(initialState);
                const auto *geometry = lock.getGdp();
                if (!geometry)
                    return "LBMInitialState has no readable geometry.";
                if (auto error = readInitialPopulations(*geometry, *candidate); !error.empty())
                    return error;
            }
            dpa_lbm::MomentUpdatePeriodicD2Q9(lattice,candidate).solve();
            for (int y=0; y<ny; ++y) for (int x=0; x<nx; ++x) {
                const auto &u = candidate->velocity(x,y);
                if (!std::isfinite(u.X()) || !std::isfinite(u.Y()))
                    return "LBMInitialState produces non-finite lattice velocity.";
            }
        } else {
            candidate->set_all_density(rho);
            candidate->set_all_velocity(ux, uy);
            // A localized density perturbation provides a visible nonuniform test.
            for (int y=ny/3; y<2*ny/3; ++y) for (int x=nx/3; x<2*nx/3; ++x)
                candidate->set_density(x,y,rho*(1.0+bump));
            auto eq=std::make_shared<dpa_lbm::LBM_EquilibriumFunction>();
            dpa_lbm::SetToEquilibrium(lattice,candidate,eq).solve();
        }

        data = std::move(candidate);
        relaxation = tau; steps_per_second = rate; cell_size = spacing; remainder = 0;
        handleModification();
        return {};
    }
    bool advance(double seconds) {
        if (!data || !std::isfinite(seconds) || seconds < 0) return false;
        double total = remainder + seconds * steps_per_second;
        if (!std::isfinite(total) || total > 1000000.0) return false;
        int n = static_cast<int>(std::floor(total + 1e-9));
        remainder = total - n;
        auto lattice=std::make_shared<dpa_lbm::LBMd2q9>(1.0,relaxation);
        auto eq=std::make_shared<dpa_lbm::LBM_EquilibriumFunction>();
        dpa_lbm::LocalCollision collide(lattice,data,eq);
        dpa_lbm::PeriodicPropagation stream(lattice,data);
        dpa_lbm::MomentUpdatePeriodicD2Q9 moments(lattice,data);
        for (int i=0; i<n; ++i) { collide.solve(); stream.solve(); moments.solve(); }
        if (n) handleModification();
        return true;
    }
protected:
    explicit SIM_LBMData(const SIM_DataFactory *f) : SIM_Geometry(f) {}
    ~SIM_LBMData() override = default;
    void initializeSubclass() override { BaseClass::initializeSubclass(); data.reset(); detail.clear(); remainder=0; }
    void makeEqualSubclass(const SIM_Data *source) override {
        BaseClass::makeEqualSubclass(source);
        const auto *src=SIM_DATA_CASTCONST(source,SIM_LBMData);
        data = src && src->data ? std::make_shared<dpa_lbm::LBMData>(*src->data) : nullptr;
        if (src) { relaxation=src->relaxation; steps_per_second=src->steps_per_second; cell_size=src->cell_size; remainder=src->remainder; }
        detail.clear();
    }
    void handleModificationSubclass(int code) override { BaseClass::handleModificationSubclass(code); detail.clear(); }
    GU_ConstDetailHandle getGeometrySubclass() const override {
        if (detail.isNull()) {
            auto *gdp=new GU_Detail();
            if (data) {
                GA_RWHandleI gx(gdp->addIntTuple(GA_ATTRIB_POINT,"grid_x",1));
                GA_RWHandleI gy(gdp->addIntTuple(GA_ATTRIB_POINT,"grid_y",1));
                GA_RWHandleD rho(gdp->addFloatTuple(GA_ATTRIB_POINT,"density",1,GA_Defaults(0.0),nullptr,nullptr,GA_STORE_REAL64));
                GA_RWHandleV3D v(gdp->addFloatTuple(GA_ATTRIB_POINT,"v",3,GA_Defaults(0.0),nullptr,nullptr,GA_STORE_REAL64));
                for (int y=0; y<data->dimension(1); ++y) for (int x=0; x<data->dimension(0); ++x) {
                    GA_Offset p=gdp->appendPointOffset();
                    gdp->setPos3(p,x*cell_size,y*cell_size,0.0);
                    gx.set(p,x); gy.set(p,y); rho.set(p,data->get_density(x,y));
                    const auto &u=data->velocity(x,y);
                    v.set(p,UT_Vector3D(u.X()*cell_size*steps_per_second,u.Y()*cell_size*steps_per_second,0));
                }
            }
            detail.allocateAndSet(gdp);
        }
        return detail;
    }
    void saveIOSubclass(std::ostream &os, SIM_DataThreadedIO *io) const override {
        BaseClass::saveIOSubclass(os,io);
        os << std::setprecision(std::numeric_limits<double>::max_digits10);
        os << "LBM1 " << (data ? data->dimension(0) : 0) << ' ' << (data ? data->dimension(1) : 0) << ' ' << relaxation << ' ' << steps_per_second << ' ' << cell_size << ' ' << remainder << '\n';
        if (data) for (int y=0; y<data->dimension(1); ++y) for (int x=0; x<data->dimension(0); ++x) {
            for (int q=0; q<9; ++q) os << data->get_f(x,y,q) << ' ';
            os << '\n';
        }
    }
    bool loadIOSubclass(UT_IStream &is, SIM_DataThreadedIO *io) override {
        if (!BaseClass::loadIOSubclass(is,io)) return false;
        UT_WorkBuffer line;
        if (!is.getLine(line)) return false;
        std::istringstream header(line.buffer());
        std::string tag; int nx=0,ny=0; double tau,rate,spacing,rest;
        if (!(header>>tag>>nx>>ny>>tau>>rate>>spacing>>rest) || tag!="LBM1" || nx<0 || ny<0 || nx>1024 || ny>1024 || ((nx==0)!=(ny==0)) || !std::isfinite(tau) || !std::isfinite(rate) || !std::isfinite(spacing) || !std::isfinite(rest) || tau<0.51 || rate<=0 || spacing<=0 || rest < -1e-8 || rest>=1) return false;
        std::shared_ptr<dpa_lbm::LBMData> loaded;
        if (nx) {
            loaded=std::make_shared<dpa_lbm::LBMData>(nx,ny,9);
            for (int y=0; y<ny; ++y) for (int x=0; x<nx; ++x) {
                if (!is.getLine(line)) return false;
                std::istringstream row(line.buffer());
                for (int q=0;q<9;++q) { double f; if (!(row>>f) || !std::isfinite(f)) return false; loaded->set_f(x,y,q,f); }
                loaded->set_acceleration(x,y,pba::vec2d(0,0));
            }
            auto lattice=std::make_shared<dpa_lbm::LBMd2q9>(1.0,tau);
            dpa_lbm::MomentUpdatePeriodicD2Q9(lattice,loaded).solve();
        }
        data=std::move(loaded); relaxation=tau; steps_per_second=rate; cell_size=spacing; remainder=rest; detail.clear();
        return true;
    }
private:
    static const SIM_DopDescription *getDescription() {
        static PRM_Template templates[] = { PRM_Template() };
        static SIM_DopDescription desc(false,"dpa_lbm_data","LBM Data","Geometry",classname(),templates);
        return &desc;
    }
    std::shared_ptr<dpa_lbm::LBMData> data;
    mutable GU_DetailHandle detail;
    double relaxation=0.9, steps_per_second=24, cell_size=1, remainder=0;
    DECLARE_STANDARD_GETCASTTOTYPE();
    DECLARE_DATAFACTORY(SIM_LBMData,SIM_Geometry,"DPA LBM Data",getDescription());
};

class SIM_LBMSolver : public SIM_SingleSolver, public SIM_OptionsUser {
public:
    GETSET_DATA_FUNCS_I("nx",Nx); GETSET_DATA_FUNCS_I("ny",Ny);
    GETSET_DATA_FUNCS_F("rho",Rho); GETSET_DATA_FUNCS_F("ux",Ux); GETSET_DATA_FUNCS_F("uy",Uy);
    GETSET_DATA_FUNCS_F("tau",Tau); GETSET_DATA_FUNCS_F("rate",Rate); GETSET_DATA_FUNCS_F("spacing",Spacing); GETSET_DATA_FUNCS_F("bump",Bump);
protected:
    explicit SIM_LBMSolver(const SIM_DataFactory *f) : SIM_SingleSolver(f), SIM_OptionsUser(this) {}
    ~SIM_LBMSolver() override = default;
    SIM_Result solveSingleObjectSubclass(SIM_Engine &engine, SIM_Object &obj, SIM_ObjectArray &, const SIM_Time &dt, bool isnew) override {
        auto *state=SIM_DATA_GET(obj,"Geometry",SIM_LBMData);
        if (!state) state=SIM_DATA_CREATE(obj,"Geometry",SIM_LBMData,0);
        if (!state) return SIM_SOLVER_FAIL;
        if (isnew || !state->initialized()) {
            const auto *rawInitialState = obj.getConstNamedSubData(initialStateName);
            const auto *initialState = SIM_DATA_CASTCONST(rawInitialState, SIM_Geometry);
            if (rawInitialState && !initialState) {
                addError(&obj, SIM_MESSAGE, "LBMInitialState must be Geometry data.", UT_ERROR_ABORT);
                return SIM_SOLVER_FAIL;
            }
            const int nx=getNx(), ny=getNy();
            const double tau=getTau(), rate=getRate(), spacing=getSpacing();
            if (nx<2 || nx>1024 || ny<2 || ny>1024 || !std::isfinite(tau) || tau<0.51
                || !std::isfinite(rate) || rate<=0 || !std::isfinite(spacing) || spacing<=0) {
                addError(&obj, SIM_MESSAGE,
                         "Grid dimensions must be 2 through 1024, tau must be at least 0.51, and rate and spacing must be positive and finite.",
                         UT_ERROR_ABORT);
                return SIM_SOLVER_FAIL;
            }

            const double rho=getRho(), ux=getUx(), uy=getUy(), bump=getBump();
            if (!initialState && (!std::isfinite(rho) || rho<=0 || !std::isfinite(ux)
                || !std::isfinite(uy) || !std::isfinite(bump) || bump<=-1)) {
                addError(&obj, SIM_MESSAGE,
                         "Equilibrium initialization needs positive density, finite velocity and density perturbation greater than -1.",
                         UT_ERROR_ABORT);
                return SIM_SOLVER_FAIL;
            }

            const auto error = state->initialize(nx,ny,rho,ux,uy,tau,rate,spacing,bump,initialState);
            if (!error.empty()) {
                addError(&obj, SIM_MESSAGE, error.c_str(), UT_ERROR_ABORT);
                return SIM_SOLVER_FAIL;
            }
            return SIM_SOLVER_SUCCESS;
        }
        // Houdini can ask for a solve at creation time with a nonzero dt.
        // Advance only the part of that interval after the object's birth.
        // This makes time zero the same state for 1 or N DOP substeps.
        const double seconds = dt;
        const double end = engine.getSimulationTime();
        const double birth = obj.getCreationTime();
        if (!std::isfinite(seconds) || seconds < 0 || !std::isfinite(end)
            || !std::isfinite(birth))
            return SIM_SOLVER_FAIL;
        const double elapsed = std::clamp(end - birth, 0.0, seconds);
        if (elapsed == 0.0)
            return SIM_SOLVER_SUCCESS;
        return state->advance(elapsed) ? SIM_SOLVER_SUCCESS : SIM_SOLVER_FAIL;
    }
private:
    static const SIM_DopDescription *getDescription() {
        static PRM_Name nx("nx","Grid Width"), ny("ny","Grid Height"), rho("rho","Initial Density"), ux("ux","Initial X Velocity (lattice)"), uy("uy","Initial Y Velocity (lattice)"), tau("tau","Relaxation Time"), rate("rate","Lattice Steps per Second"), spacing("spacing","Cell Size"), bump("bump","Density Perturbation");
        static PRM_Default dnx(64), dny(64), drho(1.0), du(0.0), dtau(0.9), drate(24.0), dspacing(1.0), dbump(0.05);
        static PRM_Template params[]={ PRM_Template(PRM_INT_J,1,&nx,&dnx), PRM_Template(PRM_INT_J,1,&ny,&dny), PRM_Template(PRM_FLT_J,1,&rho,&drho), PRM_Template(PRM_FLT_J,1,&ux,&du), PRM_Template(PRM_FLT_J,1,&uy,&du), PRM_Template(PRM_FLT_J,1,&tau,&dtau), PRM_Template(PRM_FLT_J,1,&rate,&drate), PRM_Template(PRM_FLT_J,1,&spacing,&dspacing), PRM_Template(PRM_FLT_J,1,&bump,&dbump), PRM_Template() };
        static SIM_DopDescription desc(true,"dpa_lbm_solver","DPA LBM Solver",SIM_SOLVER_DATANAME,classname(),params);
        return &desc;
    }
    DECLARE_STANDARD_GETCASTTOTYPE();
    DECLARE_DATAFACTORY(SIM_LBMSolver,SIM_SingleSolver,"DPA LBM Solver",getDescription());
};
}
void initializeSIM(void *) { IMPLEMENT_DATAFACTORY(SIM_LBMData); IMPLEMENT_DATAFACTORY(SIM_LBMSolver); }
