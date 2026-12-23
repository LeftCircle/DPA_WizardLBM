cmake_minimum_required(VERSION 3.22)

project(DPA_LBMFluids
    VERSION 0.1.0
    LANGUAGES CXX
)

# Houdini 22 uses C++20 for its SDK.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY
    "${CMAKE_BINARY_DIR}/bin"
)

# Allow the solver to be built without the standalone viewer and its
# OpenImageIO / OpenGL dependencies.
option(DPALBM_BUILD_VIEWER "Build the standalone LBM viewer" ON)
option(DPALBM_BUILD_HDK "Build the Houdini HDK plugin" OFF)
option(DPALBM_BUILD_CUDA "Build the headless CUDA periodic D2Q9, D3Q19, and D3Q27 backends" OFF)

find_package(OpenMP REQUIRED)

find_package(Boost REQUIRED)
find_package(TBB CONFIG REQUIRED)




# ------------------------------------------------------------
# Utility: header-only code
# ------------------------------------------------------------

add_library(dpalbm_utility INTERFACE)

target_include_directories(dpalbm_utility
    INTERFACE
        # Allows #include "utility/nd_vector.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/include"

        # Also allows the current style: #include "nd_vector.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/include/utility"
)

#### if no longer header only, use: ####
# file(GLOB_RECURSE DPALBM_UTILITY_SOURCES CONFIGURE_DEPENDS
#     "${CMAKE_CURRENT_SOURCE_DIR}/src/utility/*.cpp"
#     "${CMAKE_CURRENT_SOURCE_DIR}/src/utility/*.C"
# )

# add_library(dpalbm_utility STATIC
#     ${DPALBM_UTILITY_SOURCES}
# )

# target_include_directories(dpalbm_utility
#     PUBLIC
#         "${CMAKE_CURRENT_SOURCE_DIR}/include"
#         "${CMAKE_CURRENT_SOURCE_DIR}/include/utility"
# )

# set_target_properties(dpalbm_utility PROPERTIES
#     POSITION_INDEPENDENT_CODE ON
# )


# ------------------------------------------------------------
# Core LBM solver
# ------------------------------------------------------------

file(GLOB_RECURSE DPALBM_CORE_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/lbm_core/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/lbm_core/*.C"
)

add_library(dpalbm_core STATIC
    ${DPALBM_CORE_SOURCES}
)

target_include_directories(dpalbm_core
    PUBLIC
        # Allows #include "lbm_core/lbm_data.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/include"

        # Also allows #include "lbm_data.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/include/lbm_core"
)

target_link_libraries(dpalbm_core
    PUBLIC
        dpalbm_utility
        OpenMP::OpenMP_CXX
        Boost::headers
        TBB::tbb
)

# Required when this static library is linked into a shared library,
# such as a Houdini plugin.
set_target_properties(dpalbm_core PROPERTIES
    POSITION_INDEPENDENT_CODE ON
)

# ------------------------------------------------------------
# Optional headless CUDA backend (not linked into Houdini or the viewer)
# ------------------------------------------------------------

if(DPALBM_BUILD_CUDA)
    include(CheckLanguage)
    check_language(CUDA)
    if(NOT CMAKE_CUDA_COMPILER)
        message(FATAL_ERROR "DPALBM_BUILD_CUDA=ON requires a CUDA compiler. Set CMAKE_CUDA_COMPILER or disable DPALBM_BUILD_CUDA.")
    endif()
    enable_language(CUDA)
    find_package(CUDAToolkit REQUIRED)

    add_library(dpalbm_cuda STATIC
        src/lbm_cuda/periodic_d2q9_cuda.cu
        src/lbm_cuda/periodic_d3_cuda.cu
    )
    target_include_directories(dpalbm_cuda
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
               "${CMAKE_CURRENT_SOURCE_DIR}/include/lbm_cuda"
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include/lbm_core"
    )
    target_link_libraries(dpalbm_cuda PRIVATE CUDA::cudart)
    set_target_properties(dpalbm_cuda PROPERTIES
        CUDA_STANDARD 17
        CUDA_STANDARD_REQUIRED ON
        CUDA_EXTENSIONS OFF
        POSITION_INDEPENDENT_CODE ON
    )

    add_executable(dpalbm_cuda_bench benchmarks/periodic_d2q9_cuda_bench.cpp)
    target_link_libraries(dpalbm_cuda_bench PRIVATE dpalbm_cuda dpalbm_core)
endif()

# ------------------------------------------------------------
# HDK
# ------------------------------------------------------------
# ------------------------------------------------------------
# Houdini HDK plugin
# ------------------------------------------------------------

if(DPALBM_BUILD_HDK)
    # set(DPALBM_BUILD_VIEWER OFF CACHE BOOL "" FORCE)
    # set(IMAGE_PROCESSING_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    # set(IMAGE_PROCESSING_BUILD_PYTHON OFF CACHE BOOL "" FORCE)

    # If the Houdini environment was sourced, help CMake locate
    # HoudiniConfig.cmake. A user can also provide CMAKE_PREFIX_PATH
    # explicitly when configuring.
    if(DEFINED ENV{HFS} AND NOT "$ENV{HFS}" STREQUAL "")
        list(APPEND CMAKE_PREFIX_PATH
            "$ENV{HFS}/toolkit/cmake"
        )
    endif()

    find_package(Houdini REQUIRED)

    # Collect the C++ files that implement the Houdini adapter.
    file(GLOB_RECURSE DPALBM_HDK_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/lbm_hdk/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/lbm_hdk/*.C"
    )

    # SOP and SIM have separate registration hooks and plugin libraries.
    list(FILTER DPALBM_HDK_SOURCES EXCLUDE REGEX "/sim_lbm\\.cpp$")
    add_library(SOP_LBM SHARED
        ${DPALBM_HDK_SOURCES}
    )

    target_include_directories(SOP_LBM
        PRIVATE
            # Supports #include "lbm_hdk/simple_hdk_test.h"
            "${CMAKE_CURRENT_SOURCE_DIR}/include"

            # Supports #include "simple_hdk_test.h"
            "${CMAKE_CURRENT_SOURCE_DIR}/include/lbm_hdk"
    )

    target_link_libraries(SOP_LBM
        PRIVATE
            dpalbm_core
            Houdini
    )

    # SideFX's CMake helper configures properties for an HDK target,
    # including its library naming and output settings.
    houdini_configure_target(SOP_LBM)

    add_library(SIM_LBM SHARED "${CMAKE_CURRENT_SOURCE_DIR}/src/lbm_hdk/sim_lbm.cpp")
    target_link_libraries(SIM_LBM PRIVATE dpalbm_core Houdini)
    houdini_configure_target(SIM_LBM)

endif()

# ------------------------------------------------------------
# Standalone viewer and executable
# ------------------------------------------------------------

if(DPALBM_BUILD_VIEWER)

    # Keep your existing OpenImageIO/OpenEXR configuration here if needed.
    set(OpenImageIO_ROOT "$ENV{HOME}/local/openimageio" CACHE PATH "")
    set(OpenEXR_ROOT "$ENV{HOME}/local/openexr" CACHE PATH "")

    # These control the third-party project's extra targets.
    set(IMAGE_PROCESSING_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(IMAGE_PROCESSING_BUILD_PYTHON OFF CACHE BOOL "" FORCE)

    add_subdirectory(
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/DPA_ImageProcessing"
        "${CMAKE_CURRENT_BINARY_DIR}/DPA_ImageProcessing"
    )

    file(GLOB_RECURSE DPALBM_VIEWER_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/viewer/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/viewer/*.C"
    )

    add_library(dpalbm_viewer STATIC
        ${DPALBM_VIEWER_SOURCES}
    )

    target_include_directories(dpalbm_viewer
        PUBLIC
            # Allows #include "viewer/lbm_viewer2D.h"
            "${CMAKE_CURRENT_SOURCE_DIR}/include"

            # Also allows #include "lbm_viewer2D.h"
            "${CMAKE_CURRENT_SOURCE_DIR}/include/viewer"
    )

    target_link_libraries(dpalbm_viewer
        PUBLIC
            dpalbm_core
            image_processing
    )

    add_executable(dpa_lbm_fluids
        "${CMAKE_CURRENT_SOURCE_DIR}/main.cpp"
    )

    target_link_libraries(dpa_lbm_fluids
        PRIVATE
            dpalbm_viewer
    )

endif()





# ------------------------------------------------------------
# Catch2 tests
# ------------------------------------------------------------

if(BUILD_TESTING)

    enable_testing()

    include(FetchContent)

    FetchContent_Declare(
        Catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG v3.8.1
    )

    # Prevent Catch2's own tests from being built.
    set(CATCH_BUILD_TESTING OFF CACHE BOOL "" FORCE)

    FetchContent_MakeAvailable(Catch2)

    file(GLOB_RECURSE TEST_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp"
    )

    list(FILTER TEST_SOURCES EXCLUDE REGEX "/tests/gpu/")

    if(DPALBM_BUILD_CUDA)
        add_executable(dpalbm_cuda_parity tests/gpu/test_periodic_d2q9_cuda.cpp)
        target_link_libraries(dpalbm_cuda_parity PRIVATE dpalbm_cuda dpalbm_core)
        add_test(NAME dpalbm_cuda_parity COMMAND dpalbm_cuda_parity)
        set_tests_properties(dpalbm_cuda_parity PROPERTIES SKIP_RETURN_CODE 77)

        add_executable(dpalbm_cuda_d3q27_parity tests/gpu/test_periodic_d3_cuda.cpp)
        target_link_libraries(dpalbm_cuda_d3q27_parity PRIVATE dpalbm_cuda dpalbm_core)
        add_test(NAME dpalbm_cuda_d3q27_parity COMMAND dpalbm_cuda_d3q27_parity)
        set_tests_properties(dpalbm_cuda_d3q27_parity PROPERTIES SKIP_RETURN_CODE 77)

        add_executable(dpalbm_cuda_d3q19_parity tests/gpu/test_periodic_d3_cuda.cpp)
        target_compile_definitions(dpalbm_cuda_d3q19_parity PRIVATE DPALBM_PARITY_Q=19)
        target_link_libraries(dpalbm_cuda_d3q19_parity PRIVATE dpalbm_cuda dpalbm_core)
        add_test(NAME dpalbm_cuda_d3q19_parity COMMAND dpalbm_cuda_d3q19_parity)
        set_tests_properties(dpalbm_cuda_d3q19_parity PROPERTIES SKIP_RETURN_CODE 77)
    endif()

    add_executable(dpalbm_tests
        ${TEST_SOURCES}
    )

    target_compile_definitions(dpalbm_tests PRIVATE
        SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    )

    target_link_libraries(dpalbm_tests
        PRIVATE
            dpalbm_core
            Catch2::Catch2WithMain
    )

    # Catch2's CMake test-discovery helper is in its extras directory.
    list(APPEND CMAKE_MODULE_PATH
        ${catch2_SOURCE_DIR}/extras
    )

    include(Catch)

    catch_discover_tests(dpalbm_tests)

endif()