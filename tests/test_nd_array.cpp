#include <catch2/catch_test_macros.hpp>
#include "nd_vector.h"

#include <array>
#include <cstddef>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <utility>

static_assert(!std::is_constructible_v<ArrayND<int, 2>, int>);
static_assert(!std::is_constructible_v<ArrayND<int, 2>, int, double>);

TEST_CASE("ArrayND stores rank-one values in a flat array", "[arraynd]") {
    const int length = 4;
    ArrayND<int, 1> array(length);
    array.fill(3);
    array(2) = 9;

    const auto& read = array;
    REQUIRE(read.size() == 4);
    CHECK(read.get_dim(0) == 4);
    CHECK(read.index(2) == 2);
    CHECK(read.at(2) == 9);
    CHECK(read.data()[2] == 9);
    CHECK(std::distance(read.begin(), read.end()) == 4);

    array.clear();
    CHECK(read.size() == 4); // clear resets values, not shape
    CHECK(read.at(2) == 0);
}

TEST_CASE("ArrayND keeps all D3Q27 populations adjacent", "[arraynd]") {
    using Array = ArrayND<double, 4>;
    const int nz = 4;
    Array populations(27, 2, 3, nz);

    const Array::Shape strides{1, 27, 54, 162};
    REQUIRE(populations.strides() == strides);
    REQUIRE(populations.size() == 27 * 2 * 3 * 4);
    for (std::size_t z = 0; z < 4; ++z)
        for (std::size_t y = 0; y < 3; ++y)
            for (std::size_t x = 0; x < 2; ++x) {
                const auto cell = x + 2 * (y + 3 * z);
                auto* block = populations.data() + cell * 27;
                for (std::size_t q = 0; q < 27; ++q) {
                    populations(q, x, y, z) = static_cast<double>(cell * 27 + q);
                    CHECK(&populations(q, x, y, z) == block + q);
                    CHECK(block[q] == static_cast<double>(cell * 27 + q));
                }
            }

    const Array::Shape last_cell_last_q{26, 1, 2, 3};
    CHECK(populations.at(last_cell_last_q) == static_cast<double>(populations.size() - 1));
}

TEST_CASE("ArrayND rank is not restricted to lattice dimensions", "[arraynd]") {
    using Array = ArrayND<int, 6>;
    const Array::Shape shape{2, 3, 2, 4, 2, 3};
    Array array(shape);

    array(1, 2, 1, 3, 1, 2) = 42;
    CHECK(array.rank == 6);
    CHECK(array.size() == 288);
    CHECK(array.data()[287] == 42);
    CHECK(array.index(1, 2, 1, 3, 1, 2) == 287);
}

TEST_CASE("ArrayND matches legacy first-index-fastest layouts", "[arraynd]") {
    Array2D<int> old2(2, 3);
    ArrayND<int, 2> new2(2, 3);
    Array3D<int> old3(9, 2, 3);
    ArrayND<int, 3> new3(9, 2, 3);

    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 2; ++x) {
            CHECK(new2.index(x, y) == static_cast<std::size_t>(old2.index(x, y)));
            for (int q = 0; q < 9; ++q)
                CHECK(new3.index(q, x, y) == static_cast<std::size_t>(old3.index(q, x, y)));
        }
}

TEST_CASE("ArrayND rejects invalid extents and checked coordinates", "[arraynd]") {
    using Array = ArrayND<int, 3>;
    using Size = Array::size_type;
    const auto max = std::numeric_limits<Size>::max();
    CHECK_THROWS_AS(Array(-1, 2, 3), std::invalid_argument);
    CHECK_THROWS_AS(Array(max / 2 + 1, 2, 3), std::length_error);

    const Array empty(max, max, 0);
    REQUIRE(empty.empty());
    CHECK(empty.size() == 0);
    CHECK(empty.get_dim(0) == max);
    CHECK_THROWS_AS(empty.at(0, 0, 0), std::out_of_range);

    Array array(2, 3, 4);
    CHECK_THROWS_AS(array.at(-1, 0, 0), std::out_of_range);
    CHECK_THROWS_AS(array.at(0, 3, 0), std::out_of_range);
    CHECK_THROWS_AS(array.at(0, 0, max), std::out_of_range);
    CHECK_THROWS_AS(array.get_dim(3), std::out_of_range);
}

TEST_CASE("ArrayND copy and move maintain shape and independent storage", "[arraynd]") {
    ArrayND<int, 2> array(2, 3);
    array.at(1, 2) = 73;

    auto copy = array;
    copy.at(1, 2) = 19;
    CHECK(array.at(1, 2) == 73);
    CHECK(copy.at(1, 2) == 19);

    const auto moved = std::move(copy);
    CHECK(moved.shape() == array.shape());
    CHECK(moved.at(1, 2) == 19);
    CHECK(copy.empty());

    ArrayND<int, 2> assigned(1, 1);
    assigned = moved;
    CHECK(assigned.shape() == moved.shape());
    CHECK(assigned.at(1, 2) == 19);
    assigned.at(1, 2) = 2;
    CHECK(moved.at(1, 2) == 19);
}
