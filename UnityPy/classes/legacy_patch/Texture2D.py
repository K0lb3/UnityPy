from typing import BinaryIO, Optional, Tuple, Union

from PIL import Image

from ...enums import BuildTarget
from ...helpers import TextureMipLayout as mips
from ...helpers.TextureSwizzler import is_switch_swizzled
from ..generated import Texture2D


def _Texture2d_get_image(self: Texture2D, mip_level: int = 0):
    """Return a stored mip level as a PIL image.

    ``mip_level`` indexes the stored mip chain. When ``m_MipsStripped`` is
    greater than zero, level 0 is the first stored (already stripped) mip, not
    the original full-resolution mip.

    Levels other than 0 are only supported for 2D textures whose format has a
    known mip layout and that are not Switch-swizzled; those cases raise
    ``NotImplementedError``. Out-of-range levels raise ``ValueError``.
    """
    from ...export import Texture2DConverter

    return Texture2DConverter.get_image_from_texture2d(self, mip_level=mip_level)


def _Texture2d_set_image(
    self: Texture2D,
    img: Union["Image.Image", str, BinaryIO],
    target_format: Optional[int] = None,
    mipmap_count: int = 1,
):
    from ...export import Texture2DConverter

    mipmap_count = max(1, mipmap_count)

    if not target_format:
        target_format = self.m_TextureFormat

    if not isinstance(img, Image.Image):
        img = Image.open(img)

    platform = self.object_reader.platform if self.object_reader is not None else 0
    img_data, tex_format = Texture2DConverter.image_to_texture2d(img, target_format, platform, self.m_PlatformBlob)
    self.m_Width = img.width
    self.m_Height = img.height

    if mipmap_count > 1:
        width = self.m_Width
        height = self.m_Height
        re_img = img
        for i in range(mipmap_count - 1):
            width //= 2
            height //= 2
            if width < 4 or height < 4:
                mipmap_count = i + 1
                break
            re_img = re_img.resize((width, height), Image.Resampling.BICUBIC)
            img_data += Texture2DConverter.image_to_texture2d(re_img, target_format)[0]

    # disable mipmaps as we don't store them ourselves by default
    if self.m_MipMap is not None:
        self.m_MipMap = mipmap_count > 1
    if self.m_MipCount is not None:
        self.m_MipCount = mipmap_count
    if self.m_MipsStripped is not None:
        self.m_MipsStripped = 0

    self.image_data = img_data
    # width * height * channel count
    self.m_CompleteImageSize = len(img_data)  # img.width * img.height * len(img.getbands())
    self.m_TextureFormat = tex_format

    if self.m_StreamData is not None:
        self.m_StreamData.path = ""
        self.m_StreamData.offset = 0
        self.m_StreamData.size = 0


def _read_data(self: Texture2D, offset: int = 0, size: Optional[int] = None) -> Union[bytes, memoryview]:
    stream = self.m_StreamData
    if not self.image_data and not (stream and stream.path):
        raise ValueError("No image data found")

    available = len(self.image_data) if self.image_data else stream.size
    if size is None:
        size = available
    if offset + size > available:
        raise ValueError(f"Texture '{self.m_Name}' data is too short for the requested range.")

    if self.image_data:
        if offset == 0 and size == len(self.image_data):
            return self.image_data
        return memoryview(self.image_data)[offset : offset + size]

    from ...helpers.ResourceReader import get_resource_data

    data = get_resource_data(stream.path, self.object_reader.assets_file, stream.offset + offset, size)
    if len(data) != size:
        raise ValueError(f"Texture '{self.m_Name}' stream is truncated.")
    return data


def _Texture2D_get_image_data(self: Texture2D) -> Union[bytes, memoryview]:
    return self.image_data or _read_data(self)


def _get_mip_chain_info(self: Texture2D, crunch_data=None) -> mips.MipChainInfo:
    width, height = self.m_Width, self.m_Height
    if width <= 0 or height <= 0:
        return mips.MipChainInfo(0, 0)

    platform = getattr(self.object_reader, "platform", 0)
    header = None
    data_size = None
    if self.m_TextureFormat in mips.CRUNCHED_FORMATS:
        # Counting levels only needs a prefix. When decoding, reuse the container.
        from ...export.Texture2DConverter import XBOX_SWAP_FORMATS, swap_bytes_for_xbox

        xbox = platform == BuildTarget.XBOX360 and self.m_TextureFormat in XBOX_SWAP_FORMATS
        prefix_size = mips.CRUNCH_HEADER.size + int(xbox)  # Xbox swaps pairs of bytes.
        prefix = _read_data(self, 0, prefix_size) if crunch_data is None else crunch_data[:prefix_size]
        if xbox:
            prefix = swap_bytes_for_xbox(prefix)
        header = mips.get_crunched_header(prefix)
    elif not is_switch_swizzled(platform, self.m_PlatformBlob):
        if self.image_data:
            data_size = len(self.image_data)
        elif self.m_StreamData and self.m_StreamData.path:
            data_size = self.m_StreamData.size

    return mips.get_mip_chain_info(
        self.m_TextureFormat,
        width,
        height,
        mip_count=self.m_MipCount,
        mip_map=self.m_MipMap,
        mips_stripped=self.m_MipsStripped,
        data_size=data_size,
        crunched_header=header,
        image_count=max(1, self.m_ImageCount),
    )


def _Texture2D_get_mip(self: Texture2D, mip_level: int) -> Tuple[Union[bytes, memoryview], int, int]:
    """Return the decoder input and dimensions for a stored mip level."""
    if mip_level < 0:
        raise ValueError("Mip level must be non-negative.")
    if self.m_Width <= 0 or self.m_Height <= 0:
        if mip_level:
            raise ValueError("An empty texture only has mip level 0.")
        return b"", 0, 0

    fmt = self.m_TextureFormat
    container = self.get_image_data() if fmt in mips.CRUNCHED_FORMATS else None
    chain = _get_mip_chain_info(self, container)
    if mip_level >= chain.mip_count:
        raise ValueError(f"Texture '{self.m_Name}' has {chain.mip_count} mip level(s), requested {mip_level}.")

    width, height = mips.get_mip_dimensions(self.m_Width, self.m_Height, chain.first_mip_level)
    platform = getattr(self.object_reader, "platform", 0)
    if (
        self.m_TextureDimension not in (None, 2)
        or is_switch_swizzled(platform, self.m_PlatformBlob)
        or fmt not in mips.BLOCK_LAYOUTS
    ):
        if mip_level:
            raise NotImplementedError("Mip selection requires a supported, non-swizzled Texture2D format.")
        data = container if container is not None else self.get_image_data()
    elif container is not None:
        data = container
    else:
        data = _read_data(self, *mips.get_mip_data_range(fmt, width, height, mip_level))

    return (data, *mips.get_mip_dimensions(width, height, mip_level))


def _Texture2D_get_mip_data_view(self: Texture2D, mip_level: int = 0) -> Union[bytes, memoryview]:
    """Return a single mip or the full container for Crunch textures."""
    return self._get_mip(mip_level)[0]


def _Texture2D_get_mip_count(self: Texture2D) -> int:
    return _get_mip_chain_info(self).mip_count


Texture2D.image = property(_Texture2d_get_image, _Texture2d_set_image)
Texture2D.get_image = _Texture2d_get_image
Texture2D.set_image = _Texture2d_set_image
Texture2D.get_image_data = _Texture2D_get_image_data
Texture2D._get_mip = _Texture2D_get_mip
Texture2D._get_mip_data_view = _Texture2D_get_mip_data_view
Texture2D._get_mip_count = _Texture2D_get_mip_count


__all__ = ("Texture2D",)
