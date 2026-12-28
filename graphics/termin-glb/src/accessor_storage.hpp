#pragma once

#include <cgltf.h>
#include <limits>

namespace termin::glb::detail {

    inline bool checked_add(size_t left, size_t right, size_t* result) {
        if (left > std::numeric_limits<size_t>::max() - right)
            return false;
        *result = left + right;
        return true;
    }

    inline bool checked_mul(size_t left, size_t right, size_t* result) {
        if (right != 0 && left > std::numeric_limits<size_t>::max() / right)
            return false;
        *result = left * right;
        return true;
    }

    inline bool buffer_view_range_is_valid(const cgltf_buffer_view* view, size_t offset, size_t size) {
        if (!view || (!view->data && (!view->buffer || !view->buffer->data)))
            return false;
        size_t end = 0;
        if (!checked_add(offset, size, &end) || end > view->size)
            return false;
        if (view->buffer) {
            size_t view_end = 0;
            if (!checked_add(view->offset, view->size, &view_end) || view_end > view->buffer->size)
                return false;
        }
        return true;
    }

    inline bool accessor_storage_is_valid(const cgltf_accessor* accessor) {
        if (!accessor || accessor->count == 0)
            return false;
        const size_t element_size = cgltf_calc_size(accessor->type, accessor->component_type);
        if (element_size == 0)
            return false;
        if (accessor->buffer_view) {
            size_t tail_size = 0;
            size_t required_size = 0;
            if (!checked_mul(accessor->stride, accessor->count - 1, &tail_size) ||
                !checked_add(accessor->offset, tail_size, &required_size) ||
                !checked_add(required_size, element_size, &required_size) ||
                !buffer_view_range_is_valid(accessor->buffer_view, 0, required_size)) {
                return false;
            }
        } else if (!accessor->is_sparse) {
            return false;
        }
        if (accessor->is_sparse) {
            const cgltf_accessor_sparse& sparse = accessor->sparse;
            size_t indices_size = 0;
            size_t values_size = 0;
            if (sparse.count > accessor->count ||
                !checked_mul(cgltf_component_size(sparse.indices_component_type), sparse.count, &indices_size) ||
                !checked_mul(element_size, sparse.count, &values_size) ||
                !buffer_view_range_is_valid(sparse.indices_buffer_view, sparse.indices_byte_offset, indices_size) ||
                !buffer_view_range_is_valid(sparse.values_buffer_view, sparse.values_byte_offset, values_size)) {
                return false;
            }
        }
        return true;
    }

} // namespace termin::glb::detail
