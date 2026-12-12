"""Wire format shared by the Python chunk, the native chunk and VoxelGrid."""

import base64
import gzip
import logging
import warnings

CHUNK_SIZE = 16
CHUNK_VOLUME = CHUNK_SIZE ** 3
_LAYOUT = "x-fastest"


def _count(raw: bytes) -> int:
    if len(raw) != CHUNK_VOLUME:
        message = f"chunk payload must contain exactly {CHUNK_VOLUME} bytes"
        logging.getLogger(__name__).error(message)
        raise ValueError(message)
    return CHUNK_VOLUME - raw.count(0)


def encode_chunk(raw: bytes) -> dict:
    """Encode bytes in x + 16*y + 256*z order, even after direct array edits."""
    return {
        "layout": _LAYOUT,
        "count": _count(raw),
        "data": base64.b64encode(gzip.compress(raw)).decode("ascii"),
    }


def decode_chunk(record: dict) -> bytes:
    """Validate metadata and bytes. For unmarked data the caller knows the old axis order."""
    if "layout" in record and record["layout"] != _LAYOUT:
        message = f"unsupported voxel chunk layout {record['layout']!r}"
        logging.getLogger(__name__).error(message)
        raise ValueError(message)
    raw = gzip.decompress(base64.b64decode(record["data"]))
    actual = _count(raw)
    if "count" in record and (type(record["count"]) is not int or record["count"] != actual):
        warnings.warn(
            f"voxel chunk count {record['count']!r} disagrees with payload, using {actual}",
            RuntimeWarning,
            stacklevel=2,
        )
    return raw
