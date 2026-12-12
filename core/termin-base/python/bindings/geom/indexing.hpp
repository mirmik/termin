#pragma once

#include "common.hpp"
#include <nanobind/stl/pair.h>
#include <utility>

namespace termin {

    inline int checked_index(nb::handle index, int size) {
        const Py_ssize_t value = PyNumber_AsSsize_t(index.ptr(), PyExc_IndexError);
        if (value == -1 && PyErr_Occurred())
            throw nb::python_error();
        if (value < 0 || value >= size)
            throw nb::index_error("Component index out of range");
        return static_cast<int>(value);
    }

    template <int Size, typename Vector> nb::class_<Vector> bind_vector_access(nb::module_& module, const char* name) {
        using Scalar = decltype(std::declval<const Vector&>()[0]);
        nb::class_<Vector> cls(module, name);
        cls.def("__len__", [](const Vector&) { return Size; })
            .def("__getitem__", [](const Vector& v, nb::handle i) { return v[checked_index(i, Size)]; })
            .def("__setitem__", [](Vector& v, nb::handle i, Scalar value) { v[checked_index(i, Size)] = value; });
        return cls;
    }

    template <int Size, typename Matrix> nb::class_<Matrix> bind_matrix_access(nb::module_& module, const char* name) {
        using Indices = std::pair<nb::object, nb::object>;
        using Scalar = decltype(std::declval<const Matrix&>()(0, 0));
        nb::class_<Matrix> cls(module, name);
        cls.def(nb::init<>())
            .def("__call__",
                 [](const Matrix& m, nb::handle col, nb::handle row) {
                     return m(checked_index(col, Size), checked_index(row, Size));
                 })
            .def("__getitem__",
                 [](const Matrix& m, const Indices& idx) {
                     return m(checked_index(idx.first, Size), checked_index(idx.second, Size));
                 })
            .def("__setitem__", [](Matrix& m, const Indices& idx, Scalar value) {
                m(checked_index(idx.first, Size), checked_index(idx.second, Size)) = value;
            });
        return cls;
    }

} // namespace termin
