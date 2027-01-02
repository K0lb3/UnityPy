from __future__ import annotations

from struct import Struct
from typing import Dict, NamedTuple, Optional, Tuple, Union

from ..enums import TextureFormat as TF

CRUNCHED_FORMATS = {TF.DXT1Crunched, TF.DXT5Crunched, TF.ETC_RGB4Crunched, TF.ETC2_RGBA8Crunched}
CRUNCH_HEADER = Struct(">2sH8xHHB")  # signature, header size, width, height, level count


class BlockLayout(NamedTuple):
    width: int
    height: int
    bytes: int
    min_blocks: int = 1

    def block_count(self, width: int, height: int) -> Tuple[int, int]:
        return (
            max(self.min_blocks, (width + self.width - 1) // self.width),
            max(self.min_blocks, (height + self.height - 1) // self.height),
        )


class CrunchedHeader(NamedTuple):
    width: int
    height: int
    mip_count: int


class MipChainInfo(NamedTuple):
    mip_count: int
    first_mip_level: int


BLOCK_LAYOUTS: Dict[int, BlockLayout] = {
    TF.Alpha8: BlockLayout(1, 1, 1),
    TF.ARGB4444: BlockLayout(1, 1, 2),
    TF.RGB24: BlockLayout(1, 1, 3),
    TF.RGBA32: BlockLayout(1, 1, 4),
    TF.ARGB32: BlockLayout(1, 1, 4),
    TF.ARGBFloat: BlockLayout(1, 1, 16),
    TF.RGB565: BlockLayout(1, 1, 2),
    TF.BGR24: BlockLayout(1, 1, 3),
    TF.R16: BlockLayout(1, 1, 2),
    TF.DXT1: BlockLayout(4, 4, 8),
    TF.DXT3: BlockLayout(4, 4, 16),
    TF.DXT5: BlockLayout(4, 4, 16),
    TF.RGBA4444: BlockLayout(1, 1, 2),
    TF.BGRA32: BlockLayout(1, 1, 4),
    TF.RHalf: BlockLayout(1, 1, 2),
    TF.RGHalf: BlockLayout(1, 1, 4),
    TF.RGBAHalf: BlockLayout(1, 1, 8),
    TF.RFloat: BlockLayout(1, 1, 4),
    TF.RGFloat: BlockLayout(1, 1, 8),
    TF.RGBAFloat: BlockLayout(1, 1, 16),
    TF.YUY2: BlockLayout(2, 1, 4),
    TF.RGB9e5Float: BlockLayout(1, 1, 4),
    TF.RGBFloat: BlockLayout(1, 1, 12),
    TF.BC6H: BlockLayout(4, 4, 16),
    TF.BC7: BlockLayout(4, 4, 16),
    TF.BC4: BlockLayout(4, 4, 8),
    TF.BC5: BlockLayout(4, 4, 16),
    TF.DXT1Crunched: BlockLayout(4, 4, 8),
    TF.DXT5Crunched: BlockLayout(4, 4, 16),
    TF.PVRTC_RGB2: BlockLayout(8, 4, 8, 2),
    TF.PVRTC_RGBA2: BlockLayout(8, 4, 8, 2),
    TF.PVRTC_RGB4: BlockLayout(4, 4, 8, 2),
    TF.PVRTC_RGBA4: BlockLayout(4, 4, 8, 2),
    TF.ETC_RGB4: BlockLayout(4, 4, 8),
    TF.ATC_RGB4: BlockLayout(4, 4, 8),
    TF.ATC_RGBA8: BlockLayout(4, 4, 16),
    TF.EAC_R: BlockLayout(4, 4, 8),
    TF.EAC_R_SIGNED: BlockLayout(4, 4, 8),
    TF.EAC_RG: BlockLayout(4, 4, 16),
    TF.EAC_RG_SIGNED: BlockLayout(4, 4, 16),
    TF.ETC2_RGB: BlockLayout(4, 4, 8),
    TF.ETC2_RGBA1: BlockLayout(4, 4, 8),
    TF.ETC2_RGBA8: BlockLayout(4, 4, 16),
    TF.ETC_RGB4_3DS: BlockLayout(4, 4, 8),
    TF.ETC_RGBA8_3DS: BlockLayout(4, 4, 16),
    TF.RG16: BlockLayout(1, 1, 2),
    TF.R8: BlockLayout(1, 1, 1),
    TF.ETC_RGB4Crunched: BlockLayout(4, 4, 8),
    TF.ETC2_RGBA8Crunched: BlockLayout(4, 4, 16),
    TF.RG32: BlockLayout(1, 1, 4),
    TF.RGB48: BlockLayout(1, 1, 6),
    TF.RGBA64: BlockLayout(1, 1, 8),
    TF.R8_SIGNED: BlockLayout(1, 1, 1),
    TF.RG16_SIGNED: BlockLayout(1, 1, 2),
    TF.RGB24_SIGNED: BlockLayout(1, 1, 3),
    TF.RGBA32_SIGNED: BlockLayout(1, 1, 4),
    TF.R16_SIGNED: BlockLayout(1, 1, 2),
    TF.RG32_SIGNED: BlockLayout(1, 1, 4),
    TF.RGB48_SIGNED: BlockLayout(1, 1, 6),
    TF.RGBA64_SIGNED: BlockLayout(1, 1, 8),
}

for fmt in TF:
    if fmt.name.startswith("ASTC_"):
        block_width, block_height = map(int, fmt.name.rsplit("_", 1)[1].split("x"))
        BLOCK_LAYOUTS[fmt] = BlockLayout(block_width, block_height, 16)


def get_mip_count(width: int, height: int) -> int:
    return max(width, height).bit_length() if min(width, height) > 0 else 0


def get_mip_width(width: int, mip_level: int) -> int:
    return max(1, width >> mip_level) if width > 0 else 0


def get_mip_height(height: int, mip_level: int) -> int:
    return max(1, height >> mip_level) if height > 0 else 0


def get_mip_dimensions(width: int, height: int, mip_level: int) -> Tuple[int, int]:
    return get_mip_width(width, mip_level), get_mip_height(height, mip_level)


def get_mip_data_size(texture_format: int, width: int, height: int, mip_level: int) -> int:
    if texture_format in CRUNCHED_FORMATS:
        raise NotImplementedError("Crunch stores the entire mip chain in one compressed container.")
    count = get_mip_count(width, height)
    if count == 0 and mip_level == 0:
        return 0
    if not 0 <= mip_level < count:
        raise ValueError(f"The {width}x{height} texture has {count} mip level(s), requested {mip_level}.")

    block = BLOCK_LAYOUTS.get(texture_format)
    if block is None:
        raise NotImplementedError(f"Texture format {texture_format} has no known mip block layout.")
    x, y = block.block_count(*get_mip_dimensions(width, height, mip_level))
    return x * y * block.bytes


def get_mip_data_range(texture_format: int, width: int, height: int, mip_level: int) -> Tuple[int, int]:
    size = get_mip_data_size(texture_format, width, height, mip_level)
    offset = sum(get_mip_data_size(texture_format, width, height, level) for level in range(mip_level))
    return offset, size


def get_chain_data_size(texture_format: int, width: int, height: int, mip_count: int) -> int:
    if mip_count <= 0:
        raise ValueError("Mip count must be positive.")
    if width <= 0 or height <= 0:
        return 0
    offset, size = get_mip_data_range(texture_format, width, height, mip_count - 1)
    return offset + size


def get_crunched_header(data: Union[bytes, bytearray, memoryview]) -> CrunchedHeader:
    if len(data) < CRUNCH_HEADER.size:
        raise ValueError("Crunch data is too short to contain a header.")
    signature, header_size, width, height, count = CRUNCH_HEADER.unpack_from(data)
    if signature != b"Hx" or header_size < CRUNCH_HEADER.size:
        raise ValueError("Invalid Crunch header.")
    if not 1 <= count <= get_mip_count(width, height):
        raise ValueError(f"Invalid Crunch mip count {count} for a {width}x{height} texture.")
    return CrunchedHeader(width, height, count)


def get_mip_chain_info(
    texture_format: int,
    width: int,
    height: int,
    mip_count: Optional[int] = None,
    mip_map: Optional[bool] = None,
    mips_stripped: Optional[int] = None,
    data_size: Optional[int] = None,
    crunched_header: Optional[CrunchedHeader] = None,
    image_count: int = 1,
) -> MipChainInfo:
    """Resolve the number of stored levels and their starting index in the original chain."""
    maximum = get_mip_count(width, height)
    if not maximum:
        return MipChainInfo(0, 0)

    if crunched_header is not None:
        w, h, count = crunched_header
        first = maximum - get_mip_count(w, h)
        if first < 0 or get_mip_dimensions(width, height, first) != (w, h):
            raise ValueError(f"Crunch dimensions {w}x{h} do not match any mip of {width}x{height}.")
        return MipChainInfo(count, first)

    stripped = max(0, mips_stripped or 0)

    # Only linear layouts have a predictable byte size per level.
    if texture_format not in BLOCK_LAYOUTS or texture_format in CRUNCHED_FORMATS:
        data_size = None

    if mip_count is not None and mip_count > 0:
        if not stripped:
            return MipChainInfo(min(mip_count, maximum), 0)
        # Counts may include stripped levels, and dimensions may already be reduced.
        candidates = [
            MipChainInfo(count, first)
            for first in (stripped, 0)
            for count in (mip_count - stripped, mip_count)
            if 0 < count <= maximum - first
        ]
        if data_size is not None:
            for candidate in candidates:
                w, h = get_mip_dimensions(width, height, candidate.first_mip_level)
                size = get_chain_data_size(texture_format, w, h, candidate.mip_count)
                if size * image_count == data_size:
                    return candidate
        # Without a data size, m_Width/m_Height may already be the reduced dimensions.
        # Only apply the strip offset when the mip count is smaller than a full chain for those dimensions.
        if mip_count <= maximum - stripped:
            return MipChainInfo(mip_count, stripped)
        if mip_count <= maximum:
            return MipChainInfo(mip_count, 0)
        return MipChainInfo(max(1, min(mip_count - stripped, maximum)), 0)

    if mip_map is False:
        return MipChainInfo(1, 0)
    if 0 < stripped < maximum:
        if data_size is not None:
            for first, count in ((stripped, maximum - stripped), (0, maximum)):
                w, h = get_mip_dimensions(width, height, first)
                size = get_chain_data_size(texture_format, w, h, count)
                if size * image_count == data_size:
                    return MipChainInfo(count, first)
        # As above, prefer already-reduced dimensions when the data cannot tell us which layout is stored.
        return MipChainInfo(maximum, 0)

    if data_size is not None:
        for level in range(maximum):
            data_size -= get_mip_data_size(texture_format, width, height, level) * image_count
            if data_size < 0:
                return MipChainInfo(max(1, level), 0)
        return MipChainInfo(maximum, 0)
    return MipChainInfo(maximum if mip_map else 1, 0)
