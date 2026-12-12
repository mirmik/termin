"""Interchange between standalone Python chunks, the native grid and its file format."""

import base64
import gzip
import json

import numpy as np
import pytest

from termin.voxels import VoxelChunk as PythonChunk
from termin.voxels import VoxelGrid, VoxelPersistence
from termin.voxels._voxels_native import VoxelChunk as NativeChunk

CHUNK_TYPES = [PythonChunk, NativeChunk]


def legacy_record(offset):
    # Independent of the current writers and their choice of layout.
    raw = bytearray(4096)
    raw[offset] = 7
    return {"data": base64.b64encode(gzip.compress(raw)).decode("ascii")}


@pytest.mark.parametrize("writer", CHUNK_TYPES)
@pytest.mark.parametrize("reader", CHUNK_TYPES)
def test_new_chunk_interchange_preserves_axis_order(writer, reader):
    chunk = writer()
    chunk.set(1, 2, 3, 7)
    chunk.set(3, 2, 1, 255)
    record = chunk.serialize()
    assert record["layout"] == "x-fastest"
    assert record["count"] == 2
    raw = gzip.decompress(base64.b64decode(record["data"]))
    assert raw[1 + 16 * 2 + 256 * 3] == 7
    restored = reader.deserialize(record)
    assert restored.get(1, 2, 3) == 7
    assert restored.get(3, 2, 1) == 255
    assert restored.non_empty_count == 2
    assert restored.data[1, 2, 3] == 7
    np.testing.assert_array_equal(restored.data, chunk.data)


@pytest.mark.parametrize(
    ("reader", "offset"),
    [(PythonChunk, 256 * 1 + 16 * 2 + 3), (NativeChunk, 1 + 16 * 2 + 256 * 3)],
)
def test_unmarked_chunks_keep_the_originating_readers_order(reader, offset):
    restored = reader.deserialize(legacy_record(offset))
    assert restored.non_empty_count == 1
    assert restored.get(1, 2, 3) == 7
    assert restored.get(3, 2, 1) == 0
    for new_reader in CHUNK_TYPES:
        assert new_reader.deserialize(restored.serialize()).get(1, 2, 3) == 7


@pytest.mark.parametrize("reader", CHUNK_TYPES)
@pytest.mark.parametrize("count", [0, -1, 4097, True, "1", None])
def test_bad_count_is_diagnosed_and_recomputed(reader, count):
    record = legacy_record(0)
    record["count"] = count
    with pytest.warns(RuntimeWarning, match="voxel chunk count"):
        restored = reader.deserialize(record)
    assert restored.non_empty_count == 1
    assert not restored.is_empty
    assert restored.serialize()["count"] == 1


def test_direct_python_array_edit_is_reflected_in_saved_count():
    chunk = PythonChunk()
    chunk.data[1, 2, 3] = 9
    record = chunk.serialize()
    assert record["count"] == 1
    assert NativeChunk.deserialize(record).get(1, 2, 3) == 9


def test_unknown_layout_is_rejected_by_all_readers():
    record = dict(legacy_record(0), layout="unsupported")
    for reader in CHUNK_TYPES:
        with pytest.raises(ValueError, match="layout"):
            reader.deserialize(record)
    with pytest.raises(ValueError, match="layout"):
        VoxelGrid.deserialize({"chunks": {"0,0,0": record}})


def test_grid_files_preserve_old_coordinates_and_exchange_new_chunks(tmp_path):
    record = legacy_record(1 + 16 * 2 + 256 * 3)
    path = tmp_path / "old.voxels"
    path.write_text(json.dumps({"version": "1.2", "chunks": {"-1,0,0": record}}), encoding="utf-8")
    grid = VoxelPersistence.load(path)
    assert grid.iter_non_empty() == [(-15, 2, 3, 7)]

    chunk = PythonChunk()
    chunk.set(1, 2, 3, 7)
    grid = VoxelGrid.direct_deserialize({"chunks": {"-1,0,0": chunk.serialize()}})
    assert grid.iter_non_empty() == [(-15, 2, 3, 7)]
    for payload in (grid.serialize(), grid.direct_serialize()):
        assert PythonChunk.deserialize(payload["chunks"]["-1,0,0"]).get(1, 2, 3) == 7

    path = tmp_path / "new.voxels"
    VoxelPersistence.save(grid, path)
    payload = json.loads(path.read_text(encoding="utf-8"))
    new_record = payload["chunks"]["-1,0,0"]
    assert new_record["layout"] == "x-fastest"
    assert new_record["count"] == 1
    assert VoxelPersistence.load(path).iter_non_empty() == [(-15, 2, 3, 7)]
    new_record["count"] = 0
    with pytest.warns(RuntimeWarning, match="voxel chunk count"):
        assert VoxelPersistence.load_from_content(json.dumps(payload)).voxel_count == 1
