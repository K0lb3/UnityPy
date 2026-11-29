from PIL import Image

from UnityPy.enums import BuildTarget, TextureFormat
from UnityPy.export.Texture2DConverter import compress_etcpak, image_to_texture2d, parse_image_data


def test_compress_etcpak_bc7():
    data = bytes([255, 0, 0, 255] * 16)
    enc = compress_etcpak(data, 4, 4, TextureFormat.BC7)
    # one 4x4 BC7 block = 16 bytes
    assert len(enc) == 16


def test_image_to_texture2d_bc7_roundtrip():
    img = Image.new("RGBA", (8, 8), (255, 0, 0, 255))
    enc, fmt = image_to_texture2d(img, TextureFormat.BC7)
    assert fmt == TextureFormat.BC7
    # 8x8 = 2x2 blocks of 16 bytes
    assert len(enc) == 64
    dec = parse_image_data(
        enc,
        8,
        8,
        TextureFormat.BC7,
        (2022, 3, 0, 0),
        BuildTarget.StandaloneWindows64,
        flip=False,
    )
    r, g, b, a = dec.getpixel((0, 0))
    assert r > 250 and g < 5 and b < 5 and a > 250
