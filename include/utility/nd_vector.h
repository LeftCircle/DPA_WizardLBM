#ifndef _ND_VECTOR_H
#define _ND_VECTOR_H

#include <algorithm>
#include <array>
#include <cassert>
#include <concepts>
#include <cstddef>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

// Fixed rank, run-time extents and one contiguous allocation.
// Axis 0 varies fastest: ArrayND<double, 4>(27, nx, ny, nz)(q, x, y, z)
// keeps all 27 populations at a cell adjacent, just like Array3D for D2Q9.
template <typename T, std::size_t Rank>
class ArrayND {
    static_assert(Rank > 0, "ArrayND requires at least one dimension");
    static_assert(!std::is_same_v<T, bool>, "Use a byte type for contiguous boolean storage");

public:
    using size_type = std::size_t;
    using Shape = std::array<size_type, Rank>;
    using iterator = typename std::vector<T>::iterator;
    using const_iterator = typename std::vector<T>::const_iterator;

    static constexpr size_type rank = Rank;

    explicit ArrayND(const Shape& extents) : _extents(extents) {
        // An empty array has no valid coordinates or useful strides.
        if (std::find(_extents.begin(), _extents.end(), size_type{0}) != _extents.end())
            return;

        size_type count = 1;
        for (size_type d = 0; d < Rank; ++d) {
            _strides[d] = count;
            if (_extents[d] > _data.max_size() / count)
                throw std::length_error("ArrayND shape exceeds maximum size");
            count *= _extents[d];
        }
        _data.resize(count);
    }

    template <std::integral... Dimensions>
        requires (sizeof...(Dimensions) == Rank)
    explicit ArrayND(Dimensions... dims)
        : ArrayND(Shape{to_size<std::invalid_argument>(dims, "Invalid ArrayND extent")...}) {}

    ArrayND(const ArrayND&) = default;
    ArrayND(ArrayND&& other) noexcept { swap(other); }
    ArrayND& operator=(ArrayND other) noexcept {
        swap(other);
        return *this;
    }

    void swap(ArrayND& other) noexcept {
        _extents.swap(other._extents);
        _strides.swap(other._strides);
        _data.swap(other._data);
    }

    const Shape& shape() const noexcept { return _extents; }
    const Shape& strides() const noexcept { return _strides; }
    size_type get_dim(size_type d) const { return _extents.at(d); }
    size_type size() const noexcept { return _data.size(); }
    bool empty() const noexcept { return _data.empty(); }

    // Like vector::operator[], these fast accessors require valid indices.
    // Use at() for inputs that have not yet been validated.
    size_type index(const Shape& coords) const noexcept {
        size_type offset = 0;
        for (size_type d = 0; d < Rank; ++d) {
            assert(coords[d] < _extents[d]);
            offset += coords[d] * _strides[d];
        }
        return offset;
    }

    template <std::integral... Indices>
        requires (sizeof...(Indices) == Rank)
    size_type index(Indices... indices) const noexcept {
        return index(Shape{static_cast<size_type>(indices)...});
    }

    T& operator()(const Shape& coords) noexcept { return _data[index(coords)]; }
    const T& operator()(const Shape& coords) const noexcept { return _data[index(coords)]; }

    template <std::integral... Indices>
        requires (sizeof...(Indices) == Rank)
    T& operator()(Indices... indices) noexcept { return _data[index(indices...)]; }

    template <std::integral... Indices>
        requires (sizeof...(Indices) == Rank)
    const T& operator()(Indices... indices) const noexcept { return _data[index(indices...)]; }

    T& at(const Shape& coords) { return _data[checked_index(coords)]; }
    const T& at(const Shape& coords) const { return _data[checked_index(coords)]; }

    template <std::integral... Indices>
        requires (sizeof...(Indices) == Rank)
    T& at(Indices... indices) {
        return at(Shape{to_size<std::out_of_range>(indices, "ArrayND coordinate out of range")...});
    }

    template <std::integral... Indices>
        requires (sizeof...(Indices) == Rank)
    const T& at(Indices... indices) const {
        return at(Shape{to_size<std::out_of_range>(indices, "ArrayND coordinate out of range")...});
    }

    void clear() { fill(T{}); }
    void fill(const T& value) { std::fill(begin(), end(), value); }
    T* data() noexcept { return _data.data(); }
    const T* data() const noexcept { return _data.data(); }
    iterator begin() noexcept { return _data.begin(); }
    iterator end() noexcept { return _data.end(); }
    const_iterator begin() const noexcept { return _data.begin(); }
    const_iterator end() const noexcept { return _data.end(); }

private:
    template <typename Error, std::integral I>
    static size_type to_size(I value, const char* message) {
        if constexpr (std::is_signed_v<I>) {
            if (value < 0)
                throw Error(message);
        }
        if constexpr (std::numeric_limits<I>::digits > std::numeric_limits<size_type>::digits) {
            if (value > static_cast<I>(std::numeric_limits<size_type>::max()))
                throw Error(message);
        }
        return static_cast<size_type>(value);
    }

    size_type checked_index(const Shape& coords) const {
        for (size_type d = 0; d < Rank; ++d) {
            if (coords[d] >= _extents[d])
                throw std::out_of_range("ArrayND coordinate out of range");
        }
        return index(coords);
    }

    Shape _extents{};
    Shape _strides{};
    std::vector<T> _data;
};

// Keep the existing D2Q9 arrays and their resize behavior unchanged.

template <typename T>
class Array2D {
public:
	using iterator = typename std::vector<T>::iterator;
    using const_iterator = typename std::vector<T>::const_iterator;

	Array2D(int x_dim, int y_dim) : _dims{x_dim, y_dim} {
		_data.resize(x_dim * y_dim);
	}

	int index(int x_idx, int y_idx) const noexcept {
		return x_idx + _dims[0] * y_idx;
	}

	T& operator()(int x_idx, int y_idx) {
		return _data[index(x_idx, y_idx)];
	}

	const T& operator()(int x_idx, int y_idx) const {
		return _data[index(x_idx, y_idx)];
	}

	int get_x_dim() const noexcept { return _dims[0]; }
	int get_y_dim() const noexcept { return _dims[1]; }
	int get_dim(int d) const { return _dims[d]; }

	void clear() {
		std::fill(_data.begin(), _data.end(), T());
	}

	void fill(T val){
		std::fill(_data.begin(), _data.end(), val);
	}

	iterator begin() { return _data.begin(); }
	iterator end() { return _data.end(); }

	const_iterator begin() const { return _data.begin(); }
	const_iterator end() const { return _data.end(); }

	T* data() noexcept { return _data.data(); }

private:
	int _dims[2];
	std::vector<T> _data;
};

template <typename T>
class Array3D {
public:
	using iterator = typename std::vector<T>::iterator;
    using const_iterator = typename std::vector<T>::const_iterator;
	Array3D(int x_dim, int y_dim, int z_dim) : _dims{x_dim, y_dim, z_dim} {
		_data.resize(x_dim * y_dim * z_dim);
	}

	int index(int x_idx, int y_idx, int z_idx) const noexcept {
		return x_idx + _dims[0] * (y_idx + _dims[1] * z_idx);
	}

	T& operator()(int x_idx, int y_idx, int z_idx) {
		return _data[index(x_idx, y_idx, z_idx)];
	}

	const T& operator()(int x_idx, int y_idx, int z_idx) const {
		return _data[index(x_idx, y_idx, z_idx)];
	}

	int get_x_dim() const noexcept { return _dims[0]; }
	int get_y_dim() const noexcept { return _dims[1]; }
	int get_z_dim() const noexcept { return _dims[2]; }
	int get_dim(int d) const { return _dims[d]; }

	void resize_dimension(int d, int size) {
		_dims[d] = size;
		_data.resize(_dims[0] * _dims[1] * _dims[2]);
	}

	void clear() {
		std::fill(_data.begin(), _data.end(), T());
	}

	void fill(T val){
		std::fill(_data.begin(), _data.end(), val);
	}

	iterator begin() { return _data.begin(); }
	iterator end() { return _data.end(); }

	const_iterator begin() const { return _data.begin(); }
	const_iterator end() const { return _data.end(); }

	T* data() noexcept { return _data.data(); }

private:
	int _dims[3];
	std::vector<T> _data;
};


#endif
