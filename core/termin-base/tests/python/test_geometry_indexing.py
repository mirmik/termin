import pytest

from termin.geombase import Mat33, Mat33f, Mat44, Mat44f, Vec2, Vec2f, Vec2i, Vec3, Vec3f, Vec3i, Vec4, Vec4f


@pytest.mark.parametrize("vector_type", [Vec2, Vec2f, Vec2i, Vec3, Vec3f, Vec3i, Vec4, Vec4f])
def test_vector_access_rejects_out_of_range_indices(vector_type):
    vector = vector_type()
    for i in range(len(vector)):
        vector[i] = i + 1
        assert vector[i] == i + 1
    before = tuple(vector)
    for invalid in (-1, len(vector), 2**100, -(2**100)):
        with pytest.raises(IndexError):
            vector[invalid]
        with pytest.raises(IndexError):
            vector[invalid] = -1
        assert tuple(vector) == before


@pytest.mark.parametrize("matrix_type, size", [(Mat33, 3), (Mat33f, 3), (Mat44, 4), (Mat44f, 4)])
def test_matrix_access_checks_each_axis(matrix_type, size):
    matrix = matrix_type()
    for col in range(size):
        for row in range(size):
            matrix[col, row] = col * size + row
    before = matrix.to_rows()
    for col in range(size):
        for row in range(size):
            assert matrix(col, row) == matrix[col, row] == before[row][col] == col * size + row

    for invalid in (-1, size, 2**100, -(2**100)):
        for col, row in ((invalid, 1), (1, invalid)):
            with pytest.raises(IndexError):
                matrix(col, row)
            with pytest.raises(IndexError):
                matrix[col, row]
            with pytest.raises(IndexError):
                matrix[col, row] = -1
            assert matrix.to_rows() == before
